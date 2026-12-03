/* r3dacted Time Sync: a small replacement for Windows time sync.
 *
 * Run without arguments it shows a settings window that installs itself to
 * Program Files and registers a scheduled task (running as SYSTEM). The task
 * runs "r3dactedTimeSync.exe /sync", which asks an NTP server for the time and
 * sets the system clock. Works on Windows XP and later.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "ntp.h"
#include "resource.h"

#define APP_DIR          L"r3dactedTimeSync"
#define TASK_NAME        L"r3dactedTimeSync"
#define TASK_BOOT_XP     L"r3dactedTimeSync-Startup" /* XP tasks have one trigger each */
#define SHORTCUT_NAME    L"r3dacted Time Sync.lnk"
#define DEFAULT_SERVERS  L"gateway, pool.ntp.org, time.nist.gov"
#define DEFAULT_INTERVAL 480   /* 8 h: PC clocks drift seconds per day, codes allow ~30 s */
#define MAX_INTERVAL     1439  /* schtasks /sc minute limit on XP */
#define STEP_MIN_MS      50    /* errors smaller than this leave the clock alone */
#define TASK_TRIES       6     /* at boot the network may need a minute to come up */
#define TASK_RETRY_MS    10000
#define LOG_MAX          (256 * 1024)
#define WM_APP_SYNCDONE  (WM_APP + 1)

typedef struct {
    wchar_t servers[1024];
    int interval;  /* minutes */
    int boot;      /* also sync at startup */
} Config;

static HINSTANCE g_inst;
static HWND g_dlg;
static wchar_t g_self[MAX_PATH];                  /* this exe */
static wchar_t g_dir[MAX_PATH], g_exe[MAX_PATH];  /* install location */
static wchar_t g_ini[MAX_PATH], g_log[MAX_PATH];
static volatile LONG g_syncing;

/* ---------- small helpers ---------- */

static int is_xp(void)
{
    OSVERSIONINFOW v;
    v.dwOSVersionInfoSize = sizeof(v);
    GetVersionExW(&v);
    return v.dwMajorVersion < 6;
}

/* Own check instead of IsUserAnAdmin, which older shell32 versions only
   export by ordinal. */
static int is_admin(void)
{
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins;
    BOOL member = FALSE;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &admins))
        return 0;
    if (!CheckTokenMembership(NULL, admins, &member)) member = FALSE;
    FreeSid(admins);
    return member != FALSE;
}

static int file_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void path_join(wchar_t *out, const wchar_t *dir, const wchar_t *name)
{
    _snwprintf(out, MAX_PATH, L"%s\\%s", dir, name);
    out[MAX_PATH - 1] = 0;
}

static void dir_of(wchar_t *out, const wchar_t *path)
{
    wchar_t *slash;
    lstrcpynW(out, path, MAX_PATH);
    slash = wcsrchr(out, L'\\');
    if (slash) *slash = 0;
}

static void init_paths(void)
{
    wchar_t pf[MAX_PATH];
    GetModuleFileNameW(NULL, g_self, MAX_PATH);
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, 0, pf)) &&
        !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
        lstrcpyW(pf, L"C:\\Program Files");
    path_join(g_dir, pf, APP_DIR);
    path_join(g_exe, g_dir, L"r3dactedTimeSync.exe");
    path_join(g_ini, g_dir, L"settings.ini");
    path_join(g_log, g_dir, L"sync.log");
}

/* ---------- settings ---------- */

static void config_load(const wchar_t *ini, Config *c)
{
    GetPrivateProfileStringW(L"sync", L"servers", DEFAULT_SERVERS, c->servers, 1024, ini);
    c->interval = (int)GetPrivateProfileIntW(L"sync", L"interval_minutes", DEFAULT_INTERVAL, ini);
    if (c->interval < 1 || c->interval > MAX_INTERVAL) c->interval = DEFAULT_INTERVAL;
    c->boot = GetPrivateProfileIntW(L"sync", L"at_startup", 1, ini) != 0;
}

static int config_save(const wchar_t *ini, const Config *c)
{
    wchar_t num[16];
    if (!WritePrivateProfileStringW(L"sync", L"servers", c->servers, ini)) return 0;
    _snwprintf(num, 16, L"%d", c->interval);
    num[15] = 0;
    WritePrivateProfileStringW(L"sync", L"interval_minutes", num, ini);
    WritePrivateProfileStringW(L"sync", L"at_startup", c->boot ? L"1" : L"0", ini);
    return 1;
}

/* ---------- log ---------- */

static void log_line(const wchar_t *path, const wchar_t *msg)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    SYSTEMTIME st;
    wchar_t line[800];
    char u8[2400];
    HANDLE h;
    DWORD w;
    int n;

    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > LOG_MAX) {
        wchar_t old[MAX_PATH + 8];
        _snwprintf(old, MAX_PATH + 8, L"%s.old", path);
        old[MAX_PATH + 7] = 0;
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
    }
    GetLocalTime(&st);
    _snwprintf(line, 800, L"%04u-%02u-%02u %02u:%02u:%02u  %s\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    line[799] = 0;
    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, u8, sizeof(u8), NULL, NULL);
    h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    if (n > 1) WriteFile(h, u8, (DWORD)(n - 1), &w, NULL);
    CloseHandle(h);
}

/* Appends the last few lines of the log to out. */
static void log_tail(const wchar_t *path, wchar_t *out, int outlen)
{
    char buf[3072];
    wchar_t wbuf[3072];
    HANDLE h;
    DWORD size, got = 0;
    char *start = buf;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        wcsncat(out, L"(no syncs yet)", outlen - lstrlenW(out) - 1);
        return;
    }
    size = GetFileSize(h, NULL);
    if (size > sizeof(buf) - 1) SetFilePointer(h, (LONG)(size - (sizeof(buf) - 1)), NULL, FILE_BEGIN);
    ReadFile(h, buf, sizeof(buf) - 1, &got, NULL);
    CloseHandle(h);
    buf[got] = 0;
    if (size > sizeof(buf) - 1) {  /* started mid-line: skip to the next one */
        char *nl = strchr(buf, '\n');
        if (nl) start = nl + 1;
    }
    MultiByteToWideChar(CP_UTF8, 0, start, -1, wbuf, 3072);
    wbuf[3071] = 0;
    wcsncat(out, wbuf[0] ? wbuf : L"(no syncs yet)", outlen - lstrlenW(out) - 1);
}

/* ---------- sync ---------- */

static int set_clock(__int64 offset_ms)
{
    __int64 t = unix_now_ms() + offset_ms;
    ULARGE_INTEGER u;
    FILETIME ft;
    SYSTEMTIME st;

    u.QuadPart = (unsigned __int64)t * 10000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &st)) return 0;
    return SetSystemTime(&st);  /* UTC; enables SE_SYSTEMTIME_NAME itself */
}

/* Measures the offset and steps the clock if needed. msg gets a one-line
   result for the log. Returns 1 when the clock is now right. */
static int do_sync(const wchar_t *servers, int tries, wchar_t *msg, int msglen)
{
    NtpResult r;
    int i;

    memset(&r, 0, sizeof(r));
    for (i = 0; i < tries; i++) {
        if (i) Sleep(TASK_RETRY_MS);
        ntp_sync(servers, &r);
        if (r.ok) break;
    }

    if (!r.ok) {
        _snwprintf(msg, msglen, L"Sync failed%s: %s", tries > 1 ? L" (all tries)" : L"", r.error);
    } else if (r.offset_ms > -STEP_MIN_MS && r.offset_ms < STEP_MIN_MS) {
        _snwprintf(msg, msglen, L"Clock OK: off by %+d ms (%s, round trip %d ms)",
                   (int)r.offset_ms, r.server, (int)r.delay_ms);
    } else if (!set_clock(r.offset_ms)) {
        DWORD e = GetLastError();
        _snwprintf(msg, msglen, L"Clock is off by %+.3f s but could not be set (error %lu%s)",
                   (double)r.offset_ms / 1000.0, e, e == ERROR_PRIVILEGE_NOT_HELD ? L": needs admin" : L"");
        r.ok = 0;
    } else {
        _snwprintf(msg, msglen, L"Clock set: was off by %+.3f s (%s, round trip %d ms)",
                   (double)r.offset_ms / 1000.0, r.server, (int)r.delay_ms);
    }
    msg[msglen - 1] = 0;
    return r.ok;
}

/* The scheduled task runs this: settings and log live next to the exe. */
static int sync_mode(void)
{
    HANDLE mtx = CreateMutexW(NULL, FALSE, L"Global\\r3dactedTimeSync.Sync");
    wchar_t dir[MAX_PATH], ini[MAX_PATH], log[MAX_PATH], msg[512];
    Config c;
    WSADATA wsa;
    int ok;

    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) return 0;  /* one already running */
    dir_of(dir, g_self);
    path_join(ini, dir, L"settings.ini");
    path_join(log, dir, L"sync.log");
    config_load(ini, &c);
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        log_line(log, L"Sync failed: could not start Winsock");
        return 1;
    }
    ok = do_sync(c.servers, TASK_TRIES, msg, 512);
    log_line(log, msg);
    WSACleanup();
    if (mtx) CloseHandle(mtx);
    return ok ? 0 : 1;
}

/* ---------- scheduled tasks ---------- */

/* Runs schtasks.exe hidden. Returns its exit code (-1 if it didn't start);
   out (optional) gets its output. */
static int run_schtasks(const wchar_t *args, wchar_t *out, int outlen)
{
    wchar_t exe[MAX_PATH], cmd[2048];
    SECURITY_ATTRIBUTES sa;
    HANDLE rd, wr, nul;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    char buf[4096];
    DWORD got, total = 0, code = (DWORD)-1;

    if (out && outlen) out[0] = 0;
    GetSystemDirectoryW(exe, MAX_PATH);
    lstrcatW(exe, L"\\schtasks.exe");
    _snwprintf(cmd, 2048, L"\"%s\" %s", exe, args);
    cmd[2047] = 0;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul;   /* never wait for a password prompt */
    si.hStdOutput = wr;
    si.hStdError = wr;
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        return -1;
    }
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);

    for (;;) {
        char tmp[512];
        if (!ReadFile(rd, tmp, sizeof(tmp), &got, NULL) || got == 0) break;
        if (total + got < sizeof(buf)) { memcpy(buf + total, tmp, got); total += got; }
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (out && outlen) {
        int n;
        buf[total] = 0;
        n = MultiByteToWideChar(CP_OEMCP, 0, buf, -1, out, outlen);
        out[outlen - 1] = 0;
        for (n = lstrlenW(out); n > 0 && (out[n - 1] == L'\r' || out[n - 1] == L'\n' || out[n - 1] == L' '); n--)
            out[n - 1] = 0;
    }
    return (int)code;
}

static int task_exists(void)
{
    if (is_xp()) {
        /* XP's schtasks can't query a single task, but each task is a .job file */
        wchar_t win[MAX_PATH], job[MAX_PATH];
        GetWindowsDirectoryW(win, MAX_PATH);
        _snwprintf(job, MAX_PATH, L"%s\\Tasks\\%s.job", win, TASK_NAME);
        job[MAX_PATH - 1] = 0;
        return file_exists(job);
    }
    return run_schtasks(L"/query /tn \"" TASK_NAME L"\"", NULL, 0) == 0;
}

static void delete_tasks(void)
{
    run_schtasks(L"/delete /tn \"" TASK_NAME L"\" /f", NULL, 0);
    run_schtasks(L"/delete /tn \"" TASK_BOOT_XP L"\" /f", NULL, 0);
}

static void xml_escape(const wchar_t *in, wchar_t *out, int outlen)
{
    int n = 0;
    for (; *in && n < outlen - 6; in++) {
        const wchar_t *rep = NULL;
        if (*in == L'&') rep = L"&amp;";
        else if (*in == L'<') rep = L"&lt;";
        else if (*in == L'>') rep = L"&gt;";
        if (rep) { while (*rep) out[n++] = *rep++; }
        else out[n++] = *in;
    }
    out[n] = 0;
}

/* Vista+: one task with both triggers, described in XML so it also runs on
   battery and catches up on runs missed while the PC was off. */
static int create_task_xml(const Config *c, wchar_t *err, int errlen)
{
    wchar_t xml[4096], exe[MAX_PATH * 2], tmp[MAX_PATH], path[MAX_PATH], args[MAX_PATH + 64];
    SYSTEMTIME st;
    HANDLE h;
    DWORD w;
    WCHAR bom = 0xFEFF;
    int rc;

    xml_escape(g_exe, exe, MAX_PATH * 2);
    GetLocalTime(&st);
    _snwprintf(xml, 4096,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo><Description>Sets the system clock from NTP. Created by r3dacted Time Sync.</Description></RegistrationInfo>\r\n"
        L"  <Triggers>\r\n"
        L"    <TimeTrigger>\r\n"
        L"      <StartBoundary>%04u-%02u-%02uT%02u:%02u:00</StartBoundary>\r\n"
        L"      <Repetition><Interval>PT%dM</Interval><StopAtDurationEnd>false</StopAtDurationEnd></Repetition>\r\n"
        L"      <Enabled>true</Enabled>\r\n"
        L"    </TimeTrigger>\r\n"
        L"%s"
        L"  </Triggers>\r\n"
        L"  <Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
        L"    <ExecutionTimeLimit>PT10M</ExecutionTimeLimit>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\"><Exec><Command>%s</Command><Arguments>/sync</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, c->interval,
        c->boot ? L"    <BootTrigger><Enabled>true</Enabled></BootTrigger>\r\n" : L"",
        exe);
    xml[4095] = 0;

    GetTempPathW(MAX_PATH, tmp);
    path_join(path, tmp, L"r3dactedTimeSync-task.xml");
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        _snwprintf(err, errlen, L"could not write %s (error %lu)", path, GetLastError());
        err[errlen - 1] = 0;
        return 0;
    }
    WriteFile(h, &bom, sizeof(bom), &w, NULL);
    WriteFile(h, xml, (DWORD)(lstrlenW(xml) * sizeof(wchar_t)), &w, NULL);
    CloseHandle(h);

    _snwprintf(args, MAX_PATH + 64, L"/create /tn \"%s\" /xml \"%s\" /f", TASK_NAME, path);
    args[MAX_PATH + 63] = 0;
    rc = run_schtasks(args, err, errlen);
    DeleteFileW(path);
    return rc == 0;
}

/* XP: Task Scheduler 1.0 has no XML, and a task has one trigger. */
static int create_tasks_xp(const Config *c, wchar_t *err, int errlen)
{
    wchar_t args[MAX_PATH + 160];
    _snwprintf(args, MAX_PATH + 160,
               L"/create /tn \"%s\" /tr \"\\\"%s\\\" /sync\" /sc minute /mo %d /ru \"SYSTEM\"",
               TASK_NAME, g_exe, c->interval);
    args[MAX_PATH + 159] = 0;
    if (run_schtasks(args, err, errlen) != 0) return 0;
    if (c->boot) {
        _snwprintf(args, MAX_PATH + 160,
                   L"/create /tn \"%s\" /tr \"\\\"%s\\\" /sync\" /sc onstart /ru \"SYSTEM\"",
                   TASK_BOOT_XP, g_exe);
        args[MAX_PATH + 159] = 0;
        if (run_schtasks(args, err, errlen) != 0) return 0;
    }
    return 1;
}

/* ---------- install / uninstall ---------- */

static void shortcut_path(wchar_t *out)
{
    wchar_t d[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, d))) { out[0] = 0; return; }
    path_join(out, d, SHORTCUT_NAME);
}

static int make_shortcut(const wchar_t *target, const wchar_t *lnk)
{
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl);
    if (FAILED(hr)) return 0;
    sl->lpVtbl->SetPath(sl, target);
    sl->lpVtbl->SetDescription(sl, L"r3dacted Time Sync settings");
    hr = sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
    if (SUCCEEDED(hr)) {
        hr = pf->lpVtbl->Save(pf, lnk, TRUE);
        pf->lpVtbl->Release(pf);
    }
    sl->lpVtbl->Release(sl);
    return SUCCEEDED(hr);
}

static int install(const Config *c, wchar_t *msg, int msglen)
{
    wchar_t err[1024], lnk[MAX_PATH];
    int ok;

    if (!CreateDirectoryW(g_dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        _snwprintf(msg, msglen, L"Install failed: could not create %s (error %lu).", g_dir, GetLastError());
        msg[msglen - 1] = 0;
        return 0;
    }
    if (lstrcmpiW(g_self, g_exe) != 0 && !CopyFileW(g_self, g_exe, FALSE)) {
        _snwprintf(msg, msglen, L"Install failed: could not copy the program to %s (error %lu). "
                   L"If a sync is running, try again in a minute.", g_exe, GetLastError());
        msg[msglen - 1] = 0;
        return 0;
    }
    if (!config_save(g_ini, c)) {
        _snwprintf(msg, msglen, L"Install failed: could not write %s (error %lu).", g_ini, GetLastError());
        msg[msglen - 1] = 0;
        return 0;
    }

    delete_tasks();
    ok = is_xp() ? create_tasks_xp(c, err, 1024) : create_task_xml(c, err, 1024);
    if (!ok) {
        _snwprintf(msg, msglen, L"Install failed: could not create the scheduled task.\r\nschtasks: %s", err);
        msg[msglen - 1] = 0;
        return 0;
    }

    shortcut_path(lnk);
    if (lnk[0]) make_shortcut(g_exe, lnk);

    /* first sync right away; also triggers any firewall prompt now */
    run_schtasks(L"/run /tn \"" TASK_NAME L"\"", NULL, 0);
    _snwprintf(msg, msglen, L"Installed. The clock is synced every %d minutes%s. A first sync is running now.",
               c->interval, c->boot ? L" and at startup" : L"");
    msg[msglen - 1] = 0;
    return 1;
}

static void uninstall(wchar_t *msg, int msglen)
{
    wchar_t lnk[MAX_PATH], old[MAX_PATH + 8];
    int later = 0;

    delete_tasks();
    shortcut_path(lnk);
    if (lnk[0]) DeleteFileW(lnk);
    DeleteFileW(g_ini);
    DeleteFileW(g_log);
    _snwprintf(old, MAX_PATH + 8, L"%s.old", g_log);
    old[MAX_PATH + 7] = 0;
    DeleteFileW(old);
    if (lstrcmpiW(g_self, g_exe) == 0) {
        /* can't delete the running exe: remove it at the next restart */
        MoveFileExW(g_exe, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(g_dir, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        later = 1;
    } else {
        DeleteFileW(g_exe);
        RemoveDirectoryW(g_dir);
    }
    lstrcpynW(msg, later ? L"Uninstalled. The scheduled task is gone; the program file is removed at the next restart."
                         : L"Uninstalled.", msglen);
}

/* ---------- window ---------- */

static void status_add(wchar_t *buf, int len, const wchar_t *fmt, ...)
{
    int used = lstrlenW(buf);
    va_list ap;
    if (used >= len - 1) return;
    va_start(ap, fmt);
    _vsnwprintf(buf + used, len - used - 1, fmt, ap);
    va_end(ap);
    buf[len - 1] = 0;
}

static void w32time_state(wchar_t *out, int outlen)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s;
    SERVICE_STATUS ss;
    lstrcpynW(out, L"unknown", outlen);
    if (!m) return;
    s = OpenServiceW(m, L"W32Time", SERVICE_QUERY_STATUS);
    if (!s) lstrcpynW(out, L"not installed", outlen);
    else {
        if (QueryServiceStatus(s, &ss))
            lstrcpynW(out, ss.dwCurrentState == SERVICE_RUNNING
                ? L"running (it may also change the clock)" : L"not running", outlen);
        CloseServiceHandle(s);
    }
    CloseServiceHandle(m);
}

/* Fills the status box. note (optional) is the result of the last action. */
static void refresh_status(const wchar_t *note)
{
    static wchar_t buf[8192];
    TIME_ZONE_INFORMATION tz;
    DWORD z = GetTimeZoneInformation(&tz);
    long bias = tz.Bias + (z == TIME_ZONE_ID_DAYLIGHT ? tz.DaylightBias : z == TIME_ZONE_ID_STANDARD ? tz.StandardBias : 0);
    long east = -bias;
    int installed = file_exists(g_exe), task = task_exists();
    wchar_t w32[64];
    Config c;

    buf[0] = 0;
    if (note && note[0]) status_add(buf, 8192, L"%s\r\n\r\n", note);
    if (!is_admin())
        status_add(buf, 8192, L"Not running as administrator: installing and setting the clock will fail.\r\n\r\n");

    if (installed) status_add(buf, 8192, L"Installed: %s\r\n", g_exe);
    else status_add(buf, 8192, L"Not installed. Install copies the program to %s.\r\n", g_dir);
    if (task) {
        config_load(g_ini, &c);
        status_add(buf, 8192, L"Scheduled task: every %d minutes%s, runs as SYSTEM\r\n",
                   c.interval, c.boot ? L" and at startup" : L"");
    } else {
        status_add(buf, 8192, L"Scheduled task: not set up\r\n");
    }
    status_add(buf, 8192, L"Time zone: %s (UTC%c%02ld:%02ld). Check it: the clock is set in UTC.\r\n",
               z == TIME_ZONE_ID_DAYLIGHT ? tz.DaylightName : tz.StandardName,
               east < 0 ? L'-' : L'+', labs(east) / 60, labs(east) % 60);
    w32time_state(w32, 64);
    status_add(buf, 8192, L"Windows Time service: %s\r\n", w32);

    if (installed) {
        status_add(buf, 8192, L"\r\nRecent syncs:\r\n");
        log_tail(g_log, buf, 8192);
    }

    SetDlgItemTextW(g_dlg, IDC_STATUS, buf);
    /* scroll to the newest log line */
    SendDlgItemMessageW(g_dlg, IDC_STATUS, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
    SendDlgItemMessageW(g_dlg, IDC_STATUS, EM_SCROLLCARET, 0, 0);
    SetDlgItemTextW(g_dlg, IDC_INSTALL, installed || task ? L"&Update" : L"&Install");
    EnableWindow(GetDlgItem(g_dlg, IDC_UNINSTALL), installed || task);
}

/* Reads the form; returns 0 (after telling the user) if it isn't valid. */
static int read_form(HWND h, Config *c)
{
    BOOL ok;
    wchar_t *p;
    GetDlgItemTextW(h, IDC_SERVERS, c->servers, 1024);
    for (p = c->servers; *p == L' ' || *p == L','; p++) {}
    if (!*p) {
        MessageBoxW(h, L"Enter at least one NTP server.", L"r3dacted Time Sync", MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SERVERS));
        return 0;
    }
    c->interval = (int)GetDlgItemInt(h, IDC_INTERVAL, &ok, FALSE);
    if (!ok || c->interval < 1 || c->interval > MAX_INTERVAL) {
        MessageBoxW(h, L"The interval must be between 1 and 1439 minutes.", L"r3dacted Time Sync", MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_INTERVAL));
        return 0;
    }
    c->boot = IsDlgButtonChecked(h, IDC_BOOT) == BST_CHECKED;
    return 1;
}

typedef struct { wchar_t servers[1024]; wchar_t msg[512]; } SyncJob;

static unsigned __stdcall sync_thread(void *p)
{
    SyncJob *j = (SyncJob *)p;
    do_sync(j->servers, 1, j->msg, 512);
    PostMessageW(g_dlg, WM_APP_SYNCDONE, 0, (LPARAM)j);
    return 0;
}

static void set_busy(HWND h, int busy)
{
    EnableWindow(GetDlgItem(h, IDC_INSTALL), !busy);
    EnableWindow(GetDlgItem(h, IDC_SYNCNOW), !busy);
    if (busy) EnableWindow(GetDlgItem(h, IDC_UNINSTALL), FALSE);
    SetCursor(LoadCursor(NULL, busy ? IDC_WAIT : IDC_ARROW));
}

static INT_PTR CALLBACK main_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        Config c;
        g_dlg = h;
        SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                     GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
        SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        config_load(g_ini, &c);  /* defaults when not installed */
        SetDlgItemTextW(h, IDC_SERVERS, c.servers);
        SetDlgItemInt(h, IDC_INTERVAL, (UINT)c.interval, FALSE);
        CheckDlgButton(h, IDC_BOOT, c.boot ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(h, IDC_SERVERS, EM_LIMITTEXT, 1000, 0);
        SendDlgItemMessageW(h, IDC_INTERVAL, EM_LIMITTEXT, 4, 0);
        refresh_status(NULL);
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_INSTALL: {
            Config c;
            wchar_t res[1400];
            if (!read_form(h, &c)) return TRUE;
            set_busy(h, 1);
            install(&c, res, 1400);
            set_busy(h, 0);
            refresh_status(res);
            return TRUE;
        }
        case IDC_UNINSTALL: {
            wchar_t res[256];
            if (MessageBoxW(h, L"Remove the scheduled task and the installed program?",
                            L"r3dacted Time Sync", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
                return TRUE;
            set_busy(h, 1);
            uninstall(res, 256);
            set_busy(h, 0);
            refresh_status(res);
            return TRUE;
        }
        case IDC_SYNCNOW: {
            SyncJob *j;
            uintptr_t th;
            Config c;
            if (g_syncing || !read_form(h, &c)) return TRUE;
            j = (SyncJob *)calloc(1, sizeof(*j));
            if (!j) return TRUE;
            lstrcpynW(j->servers, c.servers, 1024);
            InterlockedExchange(&g_syncing, 1);
            set_busy(h, 1);
            refresh_status(L"Syncing...");
            th = _beginthreadex(NULL, 0, sync_thread, j, 0, NULL);
            if (th) CloseHandle((HANDLE)th);
            else { free(j); InterlockedExchange(&g_syncing, 0); set_busy(h, 0); refresh_status(L"Could not start the sync."); }
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(h, 0);
            return TRUE;
        }
        break;

    case WM_APP_SYNCDONE: {
        SyncJob *j = (SyncJob *)lp;
        InterlockedExchange(&g_syncing, 0);
        if (file_exists(g_exe)) log_line(g_log, j->msg);
        set_busy(h, 0);
        refresh_status(j->msg);
        free(j);
        return TRUE;
    }
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    int argc = 0, i, rc;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    INITCOMMONCONTROLSEX icc;
    WSADATA wsa;
    (void)prev; (void)cmdline; (void)show;

    g_inst = inst;
    init_paths();
    for (i = 1; argv && i < argc; i++) {
        if (_wcsicmp(argv[i], L"/sync") == 0 || _wcsicmp(argv[i], L"-sync") == 0) {
            LocalFree(argv);
            return sync_mode();
        }
    }
    if (argv) LocalFree(argv);

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);
    CoInitialize(NULL);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    rc = (int)DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_MAIN), NULL, main_proc, 0);
    WSACleanup();
    CoUninitialize();
    return rc;
}
