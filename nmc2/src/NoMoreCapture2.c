/*
 * NoMoreCapture2 - 按进程隐藏窗口（防截屏 / 防录屏）
 * ------------------------------------------------------------------
 * 原理与 NoMoreCapture 相同：
 *   1) SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)
 *      让窗口在 DWM 合成 / 截图 / 录屏 / 投屏里“不存在”。
 *   2) 该 API 只能由窗口所属进程调用，所以对其他进程的窗口，
 *      先注入一小段 Shellcode（VirtualAllocEx + WriteProcessMemory +
 *      CreateRemoteThread），让目标进程“自己”调用一次，然后释放。
 *
 * 本版特性：
 *   - 进程列表每行一张卡片，双击即隐藏/恢复；
 *   - 右侧立绘，点一下有“果冻压缩”回弹动画；
 *   - 系统应用（explorer / dwm / 各类 shell 宿主）不进列表；
 *   - 反转模式：所有进程自动隐藏，双击把某个进程放出来。
 *
 * 用法：
 *   NoMoreCapture2.exe                   图形界面
 *   NoMoreCapture2.exe --list            列出有可见窗口的进程
 *   NoMoreCapture2.exe --hide <pid|exe>  隐藏该进程所有窗口
 *   NoMoreCapture2.exe --show <pid|exe>  恢复
 *   NoMoreCapture2.exe --demo            画一个品红测试窗（自检用）
 *
 * 仅供个人隐私保护 / 学习研究，请遵守所在学校与单位的规定。
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <stdio.h>
#include <wchar.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>

#ifndef WDA_NONE
#define WDA_NONE               0x00000000
#define WDA_MONITOR            0x00000001
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

#ifndef RT_RCDATA
#define RT_RCDATA MAKEINTRESOURCE(10)
#endif

#define APP_NAME    L"NoMoreCapture2"
#define HELPER_NAME L"NoMoreCapture2_32.exe"
#define IDR_LILITH  101

#define IDC_LIST    1001
#define IDC_REFRESH 1002
#define IDC_HIDE    1003
#define IDC_SHOW    1004
#define IDC_SHOWALL 1005
#define IDC_QUIT    1006
#define IDC_STATUS  1007
#define IDC_INVERT  1008

#define TIMER_JELLY 1
#define TIMER_SCAN  2

#define MAX_ITEMS 512
#define MAX_CLOAK 2048
#define MAX_EXEMPT 512
#define MAX_TITLE 160
#define MAX_EXE   64

#define COUNT_OF(a) (sizeof(a)/sizeof((a)[0]))

/* 配色 */
#define C_BG        RGB(244,246,251)
#define C_CARD      RGB(255,255,255)
#define C_BORDER    RGB(222,226,235)
#define C_BORDER_H  RGB(176,190,218)
#define C_BORDER_S  RGB(86,132,235)
#define C_FILL_S    RGB(238,244,255)
#define C_FILL_H    RGB(249,251,255)
#define C_TEXT      RGB(30,34,42)
#define C_TEXT2     RGB(122,129,142)
#define C_ACCENT    RGB(86,132,235)
#define C_HIDDEN    RGB(240,150,60)
#define C_VISIBLE   RGB(47,163,107)
#define C_PANEL     RGB(232,238,250)
#define C_PANEL_B   RGB(214,222,240)

typedef struct { DWORD pid; WCHAR exe[MAX_EXE]; WCHAR title[MAX_TITLE]; int count; } PROC_ITEM;
typedef struct { DWORD pid; HWND hwnd; } CLOAK_ENT;
typedef struct { DWORD pid; DWORD aff; int ok; int fail; } APPLY_CTX;

static HINSTANCE g_inst;
static HWND      g_hwnd, g_hList, g_hStatus, g_hBtn[5], g_hInvert;
static HFONT     g_fontUI, g_fontName, g_fontMeta, g_fontTitle;
static HBRUSH    g_brBg;

static PROC_ITEM g_items[MAX_ITEMS];
static int       g_nitems;
static CLOAK_ENT g_cloak[MAX_CLOAK];
static int       g_ncloak;
static DWORD     g_exempt[MAX_EXEMPT];
static int       g_nexempt;
static int       g_invert;

static double    g_scale = 1.0;
static RECT      g_panelRect, g_imgHit;
static GpImage  *g_img;
static int       g_imgW, g_imgH;
static ULONG_PTR g_gpToken;
static int       g_sel = -1, g_hover = -1, g_scroll;
static int       g_jellyOn;
static DWORD     g_jellyStart;
static double    g_sx = 1.0, g_sy = 1.0;

/* ---------- 控制台输出 ---------- */
static HANDLE g_out;
static int    g_out_mode;

static void con_open(void)
{
    HANDLE h;
    DWORD type;

    if (g_out_mode) return;
    h = GetStdHandle(STD_OUTPUT_HANDLE);
    type = (h && h != INVALID_HANDLE_VALUE) ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    if (type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK) {
        g_out = h; g_out_mode = 1; return;
    }
    AttachConsole(ATTACH_PARENT_PROCESS);
    {
        HANDLE c = CreateFileW(L"CONOUT$", GENERIC_WRITE | GENERIC_READ,
                               FILE_SHARE_WRITE | FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (c != INVALID_HANDLE_VALUE) { g_out = c; g_out_mode = 2; return; }
    }
    if (h && h != INVALID_HANDLE_VALUE) { g_out = h; g_out_mode = 1; }
}

static void con_out(const WCHAR *s)
{
    DWORD w = 0;
    if (!g_out || !s) return;
    if (g_out_mode == 2) {
        WriteConsoleW(g_out, s, (DWORD)wcslen(s), &w, NULL);
    } else {
        char buf[4096];
        int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, sizeof(buf), NULL, NULL);
        if (n > 1) WriteFile(g_out, buf, (DWORD)(n - 1), &w, NULL);
    }
}

static void con_line(const WCHAR *s) { con_out(s); con_out(L"\n"); }

/* ---------- 工具函数 ---------- */
static int S(int v) { return (int)(v * g_scale + 0.5); }

static BOOL file_exists(const WCHAR *p)
{
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY));
}

static BOOL proc_exe_name(DWORD pid, WCHAR *out, int cch)
{
    HANDLE h;
    WCHAR path[MAX_PATH * 2];
    DWORD n = COUNT_OF(path);
    const WCHAR *base;

    if (!out || cch <= 0) return FALSE;
    out[0] = 0;
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return FALSE;
    path[0] = 0;
    if (QueryFullProcessImageNameW(h, 0, path, &n)) {
        base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        wcsncpy(out, base, cch - 1);
        out[cch - 1] = 0;
    }
    CloseHandle(h);
    return out[0] != 0;
}

/* 系统关键进程：绝不去碰 */
static BOOL is_critical_proc(const WCHAR *exe)
{
    static const WCHAR *list[] = {
        L"system", L"system idle process", L"registry", L"memcompression",
        L"secure system", L"smss.exe", L"csrss.exe", L"wininit.exe",
        L"winlogon.exe", L"services.exe", L"lsass.exe", L"lsaiso.exe",
        L"dwm.exe", L"fontdrvhost.exe", L"svchost.exe", L"audiodg.exe",
        L"wudfhost.exe", L"spoolsv.exe", L"explorer.exe"
    };
    int i;
    for (i = 0; i < (int)COUNT_OF(list); i++)
        if (_wcsicmp(exe, list[i]) == 0) return TRUE;
    return FALSE;
}

/* 系统应用 / shell 宿主：列表里不显示，也不去注入 */
static BOOL is_system_app(const WCHAR *exe)
{
    static const WCHAR *list[] = {
        L"explorer.exe", L"dwm.exe", L"csrss.exe", L"winlogon.exe", L"wininit.exe",
        L"services.exe", L"lsass.exe", L"lsaiso.exe", L"smss.exe", L"svchost.exe",
        L"fontdrvhost.exe", L"conhost.exe", L"dllhost.exe", L"taskhostw.exe",
        L"sihost.exe", L"ctfmon.exe", L"runtimebroker.exe", L"applicationframehost.exe",
        L"textinputhost.exe", L"shellexperiencehost.exe", L"startmenuexperiencehost.exe",
        L"searchhost.exe", L"searchapp.exe", L"lockapp.exe", L"systemsettings.exe",
        L"winstore.app.exe", L"audiodg.exe", L"spoolsv.exe", L"wudfhost.exe",
        L"backgroundtaskhost.exe", L"useroobebroker.exe", L"securityhealthsystray.exe",
        L"registry", L"memcompression", L"system", L"secure system",
        L"system idle process"
    };
    int i;
    for (i = 0; i < (int)COUNT_OF(list); i++)
        if (_wcsicmp(exe, list[i]) == 0) return TRUE;
    return FALSE;
}

/* ---------- 隐藏状态记录 ---------- */
static int cloak_has(HWND hwnd)
{
    int i;
    for (i = 0; i < g_ncloak; i++)
        if (g_cloak[i].hwnd == hwnd) return 1;
    return 0;
}

static void cloak_record(DWORD pid, HWND hwnd)
{
    int i;
    if (cloak_has(hwnd)) return;
    if (g_ncloak < MAX_CLOAK) {
        g_cloak[g_ncloak].pid = pid;
        g_cloak[g_ncloak].hwnd = hwnd;
        g_ncloak++;
    }
}

static void cloak_forget(DWORD pid)
{
    int i, j = 0;
    for (i = 0; i < g_ncloak; i++)
        if (g_cloak[i].pid != pid) g_cloak[j++] = g_cloak[i];
    g_ncloak = j;
}

static int is_exempt(DWORD pid)
{
    int i;
    for (i = 0; i < g_nexempt; i++)
        if (g_exempt[i] == pid) return 1;
    return 0;
}

static void add_exempt(DWORD pid)
{
    if (!pid || is_exempt(pid) || g_nexempt >= MAX_EXEMPT) return;
    g_exempt[g_nexempt++] = pid;
}

static void del_exempt(DWORD pid)
{
    int i, j = 0;
    for (i = 0; i < g_nexempt; i++)
        if (g_exempt[i] != pid) g_exempt[j++] = g_exempt[i];
    g_nexempt = j;
}

/* 该进程在界面上算“隐藏”还是“可见” */
static int cloak_pid_hidden(DWORD pid)
{
    int i;
    for (i = 0; i < g_ncloak; i++)
        if (g_cloak[i].pid == pid) return 1;
    return 0;
}

static int pid_hidden(DWORD pid)
{
    if (g_invert) return !is_exempt(pid);
    return cloak_pid_hidden(pid);
}

/* ---------- 注入器 ---------- */
static BOOL (WINAPI *pSetWDA)(HWND, DWORD);
static BOOL (WINAPI *pEnumMods)(HANDLE, HMODULE *, DWORD, LPDWORD, DWORD);
static DWORD (WINAPI *pBaseName)(HANDLE, HMODULE, LPWSTR, DWORD);

static ULONG_PTR local_wda(void)
{
    static ULONG_PTR addr;
    if (!addr) {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        if (u) addr = (ULONG_PTR)GetProcAddress(u, "SetWindowDisplayAffinity");
    }
    return addr;
}

static BOOL load_psapi(void)
{
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    if (!k) return FALSE;
    if (!pEnumMods) pEnumMods = (BOOL (WINAPI *)(HANDLE, HMODULE *, DWORD, LPDWORD, DWORD))
        GetProcAddress(k, "K32EnumProcessModulesEx");
    if (!pBaseName) pBaseName = (DWORD (WINAPI *)(HANDLE, HMODULE, LPWSTR, DWORD))
        GetProcAddress(k, "K32GetModuleBaseNameW");
    return pEnumMods && pBaseName;
}

static ULONG_PTR remote_module_base(HANDLE hp, const WCHAR *name)
{
    HMODULE mods[1024];
    DWORD need = 0, i, cnt;
    WCHAR buf[64];

    if (!load_psapi()) return 0;
    if (!pEnumMods(hp, mods, sizeof(mods), &need, 3 /* LIST_MODULES_ALL */)) return 0;
    cnt = need / sizeof(HMODULE);
    if (cnt > COUNT_OF(mods)) cnt = COUNT_OF(mods);
    for (i = 0; i < cnt; i++) {
        buf[0] = 0;
        if (pBaseName(hp, mods[i], buf, COUNT_OF(buf)) && _wcsicmp(buf, name) == 0)
            return (ULONG_PTR)mods[i];
    }
    return 0;
}

#ifdef _WIN64
/* sub rsp,0x28; mov rcx,hwnd; mov edx,aff; mov rax,fn; call rax; add rsp,0x28; ret */
static int build_stub(BYTE *b, HWND hwnd, DWORD aff, ULONG_PTR fn)
{
    int n = 0;
    b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xEC; b[n++] = 0x28;
    b[n++] = 0x48; b[n++] = 0xB9; memcpy(b + n, &hwnd, 8); n += 8;
    b[n++] = 0xBA; memcpy(b + n, &aff, 4); n += 4;
    b[n++] = 0x48; b[n++] = 0xB8; memcpy(b + n, &fn, 8); n += 8;
    b[n++] = 0xFF; b[n++] = 0xD0;
    b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xC4; b[n++] = 0x28;
    b[n++] = 0xC3;
    return n;
}
#else
/* push aff; push hwnd; mov eax,fn; call eax; ret */
static int build_stub(BYTE *b, HWND hwnd, DWORD aff, ULONG_PTR fn)
{
    int n = 0;
    b[n++] = 0x6A; b[n++] = (BYTE)aff;
    b[n++] = 0x68; memcpy(b + n, &hwnd, 4); n += 4;
    b[n++] = 0xB8; memcpy(b + n, &fn, 4); n += 4;
    b[n++] = 0xFF; b[n++] = 0xD0;
    b[n++] = 0xC3;
    return n;
}
#endif

/* 让同目录下的另一位数版本去注入 */
static BOOL spawn_inject(const WCHAR *helperName, DWORD pid, HWND hwnd, DWORD aff)
{
    WCHAR self[MAX_PATH], helper[MAX_PATH], cmd[MAX_PATH * 2];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR *slash;
    DWORD code = 1;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    slash = wcsrchr(self, L'\\');
    if (!slash) return FALSE;
    *(slash + 1) = 0;
    _snwprintf(helper, MAX_PATH, L"%s%s", self, helperName);
    helper[MAX_PATH - 1] = 0;
    if (!file_exists(helper)) return FALSE;

    _snwprintf(cmd, COUNT_OF(cmd), L"\"%s\" --inject %lu %llu %lu",
               helper, (unsigned long)pid, (unsigned long long)(ULONG_PTR)hwnd,
               (unsigned long)aff);
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessW(helper, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi))
        return FALSE;
    WaitForSingleObject(pi.hProcess, 5000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static BOOL remote_set_affinity(DWORD pid, HWND hwnd, DWORD aff)
{
    HANDLE hp;
    BOOL wow = FALSE;
    ULONG_PTR fn, rva, ub, la;
    HMODULE lu;
    BYTE stub[64];
    int len;
    LPVOID mem;
    SIZE_T written = 0;
    HANDLE th;
    DWORD wait;
    BOOL ok = FALSE;

    hp = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                     PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hp) return FALSE;

    IsWow64Process(hp, &wow);

#ifdef _WIN64
    if (wow) {
        CloseHandle(hp);
        return spawn_inject(HELPER_NAME, pid, hwnd, aff);
    }
#else
    {
        BOOL selfwow = FALSE;
        IsWow64Process(GetCurrentProcess(), &selfwow);
        if (selfwow && !wow) {
            CloseHandle(hp);
            return spawn_inject(L"NoMoreCapture2.exe", pid, hwnd, aff);
        }
    }
#endif

    ub = remote_module_base(hp, L"user32.dll");
    la = local_wda();
    lu = GetModuleHandleW(L"user32.dll");
    if (!ub || !la || !lu) { CloseHandle(hp); return FALSE; }
    rva = la - (ULONG_PTR)lu;
    fn = ub + rva;

    len = build_stub(stub, hwnd, aff, fn);

    mem = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { CloseHandle(hp); return FALSE; }

    if (WriteProcessMemory(hp, mem, stub, (SIZE_T)len, &written) && written == (SIZE_T)len) {
        th = CreateRemoteThread(hp, NULL, 0, (LPTHREAD_START_ROUTINE)mem, NULL, 0, NULL);
        if (th) {
            wait = WaitForSingleObject(th, 1000);
            ok = (wait == WAIT_OBJECT_0);
            CloseHandle(th);
        }
    }
    if (ok) VirtualFreeEx(hp, mem, 0, MEM_RELEASE);
    CloseHandle(hp);
    return ok;
}

static BOOL set_affinity(HWND hwnd, DWORD aff)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return FALSE;
    if (pid == GetCurrentProcessId()) {
        if (!pSetWDA) {
            HMODULE u = GetModuleHandleW(L"user32.dll");
            if (u) pSetWDA = (BOOL (WINAPI *)(HWND, DWORD))GetProcAddress(u, "SetWindowDisplayAffinity");
        }
        return pSetWDA ? pSetWDA(hwnd, aff) : FALSE;
    }
    return remote_set_affinity(pid, hwnd, aff);
}

static BOOL CALLBACK enum_apply(HWND hwnd, LPARAM lp)
{
    APPLY_CTX *c = (APPLY_CTX *)lp;
    DWORD pid = 0;

    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != c->pid) return TRUE;
    if (set_affinity(hwnd, c->aff)) {
        c->ok++;
        if (c->aff) cloak_record(pid, hwnd);
    } else {
        c->fail++;
    }
    return TRUE;
}

static void apply_pid(DWORD pid, DWORD aff, int *ok, int *fail)
{
    APPLY_CTX c;
    c.pid = pid; c.aff = aff; c.ok = 0; c.fail = 0;
    EnumWindows(enum_apply, (LPARAM)&c);
    if (ok) *ok = c.ok;
    if (fail) *fail = c.fail;
}

static void restore_all(void)
{
    int i;
    for (i = 0; i < g_ncloak; i++) {
        if (g_cloak[i].hwnd && IsWindow(g_cloak[i].hwnd))
            set_affinity(g_cloak[i].hwnd, WDA_NONE);
    }
    g_ncloak = 0;
    g_nexempt = 0;
}

/* ---------- 进程列表数据 ---------- */
static PROC_ITEM *find_item(DWORD pid)
{
    int i;
    for (i = 0; i < g_nitems; i++)
        if (g_items[i].pid == pid) return &g_items[i];
    return NULL;
}

static BOOL CALLBACK enum_collect(HWND hwnd, LPARAM lp)
{
    DWORD pid = 0;
    PROC_ITEM *it;
    WCHAR cls[64], exe[MAX_EXE];

    (void)lp;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;

    cls[0] = 0;
    GetClassNameW(hwnd, cls, COUNT_OF(cls));
    if (!_wcsicmp(cls, L"Progman") || !_wcsicmp(cls, L"WorkerW") ||
        !_wcsicmp(cls, L"Shell_TrayWnd")) return TRUE;

    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;

    it = find_item(pid);
    if (!it) {
        if (g_nitems >= MAX_ITEMS) return TRUE;
        if (!proc_exe_name(pid, exe, MAX_EXE)) return TRUE;
        if (is_system_app(exe)) return TRUE;       /* 系统应用不显示 */
        it = &g_items[g_nitems++];
        memset(it, 0, sizeof(*it));
        it->pid = pid;
        wcsncpy(it->exe, exe, MAX_EXE - 1);
    }
    if (it->count == 0) GetWindowTextW(hwnd, it->title, MAX_TITLE);
    it->count++;
    return TRUE;
}

static int cmp_item(const void *a, const void *b)
{
    const PROC_ITEM *x = (const PROC_ITEM *)a, *y = (const PROC_ITEM *)b;
    int r = _wcsicmp(x->exe, y->exe);
    if (r) return r;
    return (x->pid < y->pid) ? -1 : (x->pid > y->pid);
}

static void list_update_scroll(HWND h);

static void refresh_items(void)
{
    DWORD selpid = 0;
    int i;

    if (g_sel >= 0 && g_sel < g_nitems) selpid = g_items[g_sel].pid;

    g_nitems = 0;
    EnumWindows(enum_collect, 0);
    qsort(g_items, g_nitems, sizeof(PROC_ITEM), cmp_item);

    g_sel = -1;
    for (i = 0; i < g_nitems; i++)
        if (selpid && g_items[i].pid == selpid) { g_sel = i; break; }

    if (g_hList) {
        list_update_scroll(g_hList);
        InvalidateRect(g_hList, NULL, FALSE);
    }
}

static DWORD selected_pid(void)
{
    if (g_sel < 0 || g_sel >= g_nitems) return 0;
    return g_items[g_sel].pid;
}

/* ---------- 隐藏 / 恢复动作 ---------- */
static void set_status(const WCHAR *fmt, ...)
{
    WCHAR buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, COUNT_OF(buf) - 1, fmt, ap);
    va_end(ap);
    buf[COUNT_OF(buf) - 1] = 0;
    if (g_hStatus) SetWindowTextW(g_hStatus, buf);
}

static void do_hide(DWORD pid)
{
    WCHAR exe[MAX_EXE] = L"?";
    int ok = 0, fail = 0, ok2 = 0, fail2 = 0, black = 0;

    if (!pid) { set_status(L"先在列表里选一个进程"); return; }
    proc_exe_name(pid, exe, MAX_EXE);
    if (is_critical_proc(exe)) {
        set_status(L"已跳过系统关键进程 %s", exe);
        return;
    }
    apply_pid(pid, WDA_EXCLUDEFROMCAPTURE, &ok, &fail);
    if (!ok && fail) {
        apply_pid(pid, WDA_MONITOR, &ok2, &fail2);
        if (ok2) { ok = ok2; black = 1; }
    }
    if (ok)
        set_status(L"已隐藏 %s (PID %lu)：%d 个窗口%s%s",
                   exe, (unsigned long)pid, ok,
                   black ? L"显示为黑块" : L"在截图/录屏中不可见",
                   fail ? L"（部分失败）" : L"");
    else
        set_status(L"失败：%s (PID %lu)，%d 个窗口无法设置（权限或位数限制）",
                   exe, (unsigned long)pid, fail);
}

static void do_show(DWORD pid)
{
    WCHAR exe[MAX_EXE] = L"?";
    int ok = 0, fail = 0;

    if (!pid) { set_status(L"先在列表里选一个进程"); return; }
    proc_exe_name(pid, exe, MAX_EXE);
    apply_pid(pid, WDA_NONE, &ok, &fail);
    cloak_forget(pid);
    set_status(L"已恢复 %s (PID %lu)：%d 个窗口", exe, (unsigned long)pid, ok);
}

/* 双击：正常模式切换隐藏；反转模式切换“放行” */
static void toggle_pid(DWORD pid)
{
    WCHAR exe[MAX_EXE] = L"?";
    int ok = 0, fail = 0;

    if (!pid) return;
    proc_exe_name(pid, exe, MAX_EXE);

    if (g_invert) {
        if (is_exempt(pid)) {
            del_exempt(pid);
            apply_pid(pid, WDA_EXCLUDEFROMCAPTURE, &ok, &fail);
            set_status(L"已重新隐藏 %s (PID %lu)：%d 个窗口", exe, (unsigned long)pid, ok);
        } else {
            add_exempt(pid);
            apply_pid(pid, WDA_NONE, &ok, &fail);
            cloak_forget(pid);
            set_status(L"已放行 %s (PID %lu)：%d 个窗口", exe, (unsigned long)pid, ok);
        }
    } else {
        if (pid_hidden(pid)) do_show(pid); else do_hide(pid);
    }
    refresh_items();
    InvalidateRect(g_hList, NULL, FALSE);
}

/* ---------- 反转模式 ---------- */
typedef struct { DWORD pid; WCHAR exe[MAX_EXE]; } SCAN_CACHE;
static SCAN_CACHE g_scan[128];
static int g_scanN;

static void scan_cache_reset(void) { g_scanN = 0; }

static BOOL scan_name(DWORD pid, WCHAR *out, int cch)
{
    int i;
    for (i = 0; i < g_scanN; i++)
        if (g_scan[i].pid == pid) { wcsncpy(out, g_scan[i].exe, cch - 1); out[cch-1]=0; return TRUE; }
    if (!proc_exe_name(pid, out, cch)) return FALSE;
    if (g_scanN < (int)COUNT_OF(g_scan)) {
        g_scan[g_scanN].pid = pid;
        wcsncpy(g_scan[g_scanN].exe, out, MAX_EXE - 1);
        g_scan[g_scanN].exe[MAX_EXE - 1] = 0;
        g_scanN++;
    }
    return TRUE;
}

static BOOL CALLBACK enum_scan(HWND hwnd, LPARAM lp)
{
    DWORD pid = 0;
    WCHAR exe[MAX_EXE], cls[64];

    (void)lp;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return TRUE;
    if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;

    cls[0] = 0;
    GetClassNameW(hwnd, cls, COUNT_OF(cls));
    if (!_wcsicmp(cls, L"IME") || !_wcsicmp(cls, L"MSCTFIME UI")) return TRUE;
    if (!_wcsicmp(cls, L"Progman") || !_wcsicmp(cls, L"WorkerW") ||
        !_wcsicmp(cls, L"Shell_TrayWnd")) return TRUE;

    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    if (is_exempt(pid)) return TRUE;
    if (cloak_has(hwnd)) return TRUE;

    if (!scan_name(pid, exe, MAX_EXE)) return TRUE;
    if (is_system_app(exe) || is_critical_proc(exe)) return TRUE;

    if (set_affinity(hwnd, WDA_EXCLUDEFROMCAPTURE)) cloak_record(pid, hwnd);
    return TRUE;
}

static void invert_scan(void)
{
    scan_cache_reset();
    EnumWindows(enum_scan, 0);
}

static void enter_invert(void)
{
    g_invert = 1;
    g_nexempt = 0;
    invert_scan();
    SetTimer(g_hwnd, TIMER_SCAN, 1500, NULL);
    refresh_items();
    set_status(L"反转模式已开启：所有进程自动隐藏，双击某个进程可让它可见");
    InvalidateRect(g_hList, NULL, FALSE);
}

static void leave_invert(int restore)
{
    g_invert = 0;
    KillTimer(g_hwnd, TIMER_SCAN);
    if (restore) restore_all();
    g_nexempt = 0;
    refresh_items();
    set_status(L"反转模式已关闭");
    InvalidateRect(g_hList, NULL, FALSE);
}

/* ---------- GDI+ 绘图 ---------- */
static ARGB GP(COLORREF c, BYTE a)
{
    return ((ARGB)a << 24) | ((ARGB)GetRValue(c) << 16) | ((ARGB)GetGValue(c) << 8) | GetBValue(c);
}

static void path_round(GpPath *p, float x, float y, float w, float h, float r)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    GdipAddPathArc(p, x, y, r * 2, r * 2, 180, 90);
    GdipAddPathArc(p, x + w - r * 2, y, r * 2, r * 2, 270, 90);
    GdipAddPathArc(p, x + w - r * 2, y + h - r * 2, r * 2, r * 2, 0, 90);
    GdipAddPathArc(p, x, y + h - r * 2, r * 2, r * 2, 90, 90);
    GdipClosePathFigure(p);
}

static void draw_card(GpGraphics *g, const RECT *rc, float rad,
                      COLORREF fill, COLORREF border, float bw)
{
    GpPath *p = NULL;
    GdipCreatePath(FillModeAlternate, &p);
    path_round(p, (REAL)rc->left + 0.5f, (REAL)rc->top + 0.5f,
               (REAL)(rc->right - rc->left) - 1.0f,
               (REAL)(rc->bottom - rc->top) - 1.0f, rad);
    if (fill != CLR_INVALID) {
        GpSolidFill *b = NULL;
        GdipCreateSolidFill(GP(fill, 255), &b);
        GdipFillPath(g, (GpBrush *)b, p);
        GdipDeleteBrush((GpBrush *)b);
    }
    if (border != CLR_INVALID) {
        GpPen *pen = NULL;
        GdipCreatePen1(GP(border, 255), bw, UnitPixel, &pen);
        GdipDrawPath(g, pen, p);
        GdipDeletePen(pen);
    }
    GdipDeletePath(p);
}

static GpImage *load_png_resource(int id)
{
    HRSRC hr = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL hg;
    void *data;
    DWORD size;
    IStream *st = NULL;
    GpImage *img = NULL;
    LARGE_INTEGER zero;
    ULONG written = 0;

    if (!hr) return NULL;
    hg = LoadResource(NULL, hr);
    if (!hg) return NULL;
    data = LockResource(hg);
    size = SizeofResource(NULL, hr);
    if (!data || !size) return NULL;

    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &st))) return NULL;
    st->lpVtbl->Write(st, data, size, &written);
    zero.QuadPart = 0;
    st->lpVtbl->Seek(st, zero, STREAM_SEEK_SET, NULL);
    GdipCreateBitmapFromStream(st, (GpBitmap **)&img);
    st->lpVtbl->Release(st);
    return img;
}

/* ---------- 卡片列表控件 ---------- */
#define LIST_CLASS L"NoMoreCapture2Cards"

static int card_h(void) { return S(62); }
static int card_gap(void) { return S(9); }
static int content_h(void) { return g_nitems > 0 ? g_nitems * card_h() + (g_nitems - 1) * card_gap() : 0; }

static void list_update_scroll(HWND h)
{
    RECT rc;
    SCROLLINFO si;
    int total, page, maxs;

    if (!h) return;
    GetClientRect(h, &rc);
    page = rc.bottom - rc.top;
    total = content_h();
    maxs = total - page;
    if (maxs < 0) maxs = 0;
    if (g_scroll > maxs) g_scroll = maxs;
    if (g_scroll < 0) g_scroll = 0;

    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = total > 0 ? total - 1 : 0;
    si.nPage = (UINT)(page > 0 ? page : 1);
    si.nPos = g_scroll;
    SetScrollInfo(h, SB_VERT, &si, TRUE);
}

static void list_scroll_to(HWND h, int pos)
{
    RECT rc;
    int maxs;
    GetClientRect(h, &rc);
    maxs = content_h() - (rc.bottom - rc.top);
    if (maxs < 0) maxs = 0;
    if (pos < 0) pos = 0;
    if (pos > maxs) pos = maxs;
    if (pos != g_scroll) {
        g_scroll = pos;
        SetScrollPos(h, SB_VERT, g_scroll, TRUE);
        InvalidateRect(h, NULL, FALSE);
    }
}

static int list_hit(HWND h, int y)
{
    int i, ch = card_h(), gap = card_gap();
    y += g_scroll;
    if (y < 0) return -1;
    for (i = 0; i < g_nitems; i++) {
        int top = i * (ch + gap);
        if (y >= top && y < top + ch) return i;
    }
    return -1;
}

static RECT chip_rect(const RECT *rc, int top)
{
    RECT c;
    c.right = rc->right - S(16);
    c.left = c.right - S(58);
    c.top = top + S(9);
    c.bottom = c.top + S(20);
    return c;
}

static void draw_chip_text(HDC dc, const RECT *rc, const WCHAR *text, HFONT font)
{
    HGDIOBJ old = SelectObject(dc, font);
    RECT r = *rc;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
}

static LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        list_update_scroll(h);
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        int i, ch = card_h(), gap = card_gap();
        HDC mem;
        HBITMAP bmp;
        HGDIOBJ oldbmp;
        GpGraphics *g = NULL;

        GetClientRect(h, &rc);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        oldbmp = SelectObject(mem, bmp);
        FillRect(mem, &rc, g_brBg);

        GdipCreateFromHDC(mem, &g);
        GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
        GdipSetPixelOffsetMode(g, PixelOffsetModeHighQuality);

        /* 先画所有圆角卡片（GDI+ 抗锯齿） */
        for (i = 0; i < g_nitems; i++) {
            RECT r;
            int top = i * (ch + gap) - g_scroll;
            int hidden = pid_hidden(g_items[i].pid);
            int has_chip = g_invert ? !hidden : hidden;
            COLORREF fill, border;
            float bw;

            if (top > rc.bottom || top + ch < 0) continue;
            r.left = 0;
            r.top = top + 1;
            r.right = rc.right - 1;
            r.bottom = top + ch - 1;

            if (i == g_sel) { fill = C_FILL_S; border = C_BORDER_S; bw = 1.6f; }
            else if (i == g_hover) { fill = C_FILL_H; border = C_BORDER_H; bw = 1.0f; }
            else { fill = C_CARD; border = C_BORDER; bw = 1.0f; }
            draw_card(g, &r, (float)S(9), fill, border, bw);

            if (hidden) {
                RECT bar = { r.left + 1, r.top + S(13), r.left + S(4), r.bottom - S(13) };
                draw_card(g, &bar, (float)S(2), C_HIDDEN, CLR_INVALID, 0);
            }
            if (has_chip) {
                RECT c = chip_rect(&rc, top);
                draw_card(g, &c, (float)S(10), g_invert ? C_VISIBLE : C_HIDDEN, CLR_INVALID, 0);
            }
        }

        GdipFlush(g, FlushIntentionSync);
        GdipDeleteGraphics(g);

        /* 再画文字（GDI） */
        SetBkMode(mem, TRANSPARENT);
        for (i = 0; i < g_nitems; i++) {
            RECT r, t;
            int top = i * (ch + gap) - g_scroll;
            int hidden = pid_hidden(g_items[i].pid);
            int has_chip = g_invert ? !hidden : hidden;
            WCHAR meta[96];
            HGDIOBJ old;
            int chipRight = rc.right - S(16);

            if (top > rc.bottom || top + ch < 0) continue;
            r.left = S(18);
            r.top = top;
            r.right = rc.right - S(16);
            r.bottom = top + ch;

            /* 进程名 */
            t = r;
            t.top += S(9);
            t.bottom = t.top + S(22);
            if (has_chip) t.right = chipRight - S(58) - S(10);
            old = SelectObject(mem, g_fontName);
            SetTextColor(mem, C_TEXT);
            DrawTextW(mem, g_items[i].exe, -1, &t, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(mem, old);

            /* 窗口标题 */
            t = r;
            t.top += S(33);
            t.bottom = t.top + S(20);
            t.right = chipRight - S(4);
            old = SelectObject(mem, g_fontTitle);
            SetTextColor(mem, C_TEXT2);
            DrawTextW(mem, g_items[i].title[0] ? g_items[i].title : L"(无标题)", -1, &t,
                      DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(mem, old);

            /* PID · 窗口数 */
            _snwprintf(meta, COUNT_OF(meta), L"PID %lu · %d 窗口",
                       (unsigned long)g_items[i].pid, g_items[i].count);
            t = r;
            t.top = top + S(36);
            t.bottom = t.top + S(18);
            t.right = chipRight;
            t.left = t.right - S(150);
            old = SelectObject(mem, g_fontMeta);
            SetTextColor(mem, C_TEXT2);
            DrawTextW(mem, meta, -1, &t, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(mem, old);

            if (has_chip) {
                RECT c = chip_rect(&rc, top);
                draw_chip_text(mem, &c, g_invert ? L"可见" : L"已隐藏", g_fontMeta);
            }
        }

        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldbmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int idx = list_hit(h, GET_Y_LPARAM(lp));
        SetFocus(h);
        if (idx >= 0) {
            g_sel = idx;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        int idx = list_hit(h, GET_Y_LPARAM(lp));
        if (idx >= 0) {
            g_sel = idx;
            toggle_pid(g_items[idx].pid);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        int idx = list_hit(h, GET_Y_LPARAM(lp));
        if (idx != g_hover) {
            g_hover = idx;
            InvalidateRect(h, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT tme;
            memset(&tme, 0, sizeof(tme));
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = h;
            TrackMouseEvent(&tme);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        if (g_hover != -1) { g_hover = -1; InvalidateRect(h, NULL, FALSE); }
        return 0;

    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wp);
        list_scroll_to(h, g_scroll - d / 120 * (card_h() + card_gap()));
        return 0;
    }

    case WM_VSCROLL: {
        SCROLLINFO si;
        int pos;
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(h, SB_VERT, &si);
        pos = si.nPos;
        switch (LOWORD(wp)) {
        case SB_LINEUP: pos -= card_h() / 2; break;
        case SB_LINEDOWN: pos += card_h() / 2; break;
        case SB_PAGEUP: pos -= (int)si.nPage - S(20); break;
        case SB_PAGEDOWN: pos += (int)si.nPage - S(20); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = si.nMax; break;
        }
        list_scroll_to(h, pos);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---------- 主窗口 ---------- */
static void update_fonts(void)
{
    if (g_fontUI) DeleteObject(g_fontUI);
    if (g_fontName) DeleteObject(g_fontName);
    if (g_fontMeta) DeleteObject(g_fontMeta);
    if (g_fontTitle) DeleteObject(g_fontTitle);

    g_fontUI = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g_fontName = CreateFontW(-S(15), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g_fontMeta = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g_fontTitle = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    if (g_hStatus) SendMessageW(g_hStatus, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
    if (g_hList) SendMessageW(g_hList, WM_SETFONT, (WPARAM)g_fontName, TRUE);
    {
        int i;
        for (i = 0; i < 5; i++)
            if (g_hBtn[i]) SendMessageW(g_hBtn[i], WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        if (g_hInvert) SendMessageW(g_hInvert, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
    }
}

static void layout(HWND hwnd)
{
    RECT rc;
    int W, H, m, top, bottom, btnH, btnW, listW, panelW, i, x, y;

    GetClientRect(hwnd, &rc);
    W = rc.right; H = rc.bottom;
    m = S(14);
    btnH = S(34);
    btnW = S(108);
    panelW = S(252);
    top = S(46);
    bottom = H - m - btnH - S(10);
    listW = W - m * 3 - panelW;
    if (listW < S(240)) listW = S(240);

    if (g_hStatus) SetWindowPos(g_hStatus, NULL, m, S(14), W - 2 * m, S(22), SWP_NOZORDER);
    if (g_hList) SetWindowPos(g_hList, NULL, m, top, listW, bottom - top, SWP_NOZORDER);

    g_panelRect.left = W - m - panelW;
    g_panelRect.top = top;
    g_panelRect.right = W - m;
    g_panelRect.bottom = bottom;

    /* 立绘：等比缩放，底部居中，上面留白给标题，下面留白给提示 */
    {
        RECT area = g_panelRect;
        int aw, ah, w, h, cx, bottomY;

        area.left += S(14); area.right -= S(14);
        area.top += S(18); area.bottom -= S(40);
        aw = area.right - area.left;
        ah = area.bottom - area.top;
        if (g_imgW > 0 && g_imgH > 0 && aw > 0 && ah > 0) {
            h = ah;
            w = (int)(h * (double)g_imgW / (double)g_imgH);
            if (w > aw) { w = aw; h = (int)(w * (double)g_imgH / (double)g_imgW); }
            cx = (area.left + area.right) / 2;
            bottomY = area.bottom;
            g_imgHit.left = cx - w / 2;
            g_imgHit.right = cx + w / 2;
            g_imgHit.top = bottomY - h;
            g_imgHit.bottom = bottomY;
        } else {
            g_imgHit = area;
        }
    }

    y = H - m - btnH;
    x = m;
    for (i = 0; i < 5; i++) {
        int bw = (i == 4) ? btnW : btnW;
        int bx = (i == 4) ? (W - m - bw) : x;
        if (g_hBtn[i]) SetWindowPos(g_hBtn[i], NULL, bx, y, bw, btnH, SWP_NOZORDER);
        if (i != 4) x += bw + S(8);
    }
    if (g_hInvert)
        SetWindowPos(g_hInvert, NULL, x + S(6), y + S(6), S(150), S(24), SWP_NOZORDER);
}

static void start_jelly(void)
{
    g_jellyOn = 1;
    g_jellyStart = GetTickCount();
    SetTimer(g_hwnd, TIMER_JELLY, 15, NULL);
}

static void step_jelly(void)
{
    double t = (GetTickCount() - g_jellyStart) / 1000.0;

    if (t > 0.65) {
        g_sx = g_sy = 1.0;
        g_jellyOn = 0;
        KillTimer(g_hwnd, TIMER_JELLY);
    } else {
        double e = exp(-t / 0.085);
        g_sy = 1.0 - 0.18 * e * cos(6.283185307 * 3.1 * t);
        g_sx = 1.0 + (1.0 - g_sy) * 0.7;
    }
    InvalidateRect(g_hwnd, &g_panelRect, FALSE);
}

static void paint_main(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    HDC mem;
    HBITMAP bmp;
    HGDIOBJ oldbmp;
    GpGraphics *g = NULL;

    GetClientRect(hwnd, &rc);
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    oldbmp = SelectObject(mem, bmp);
    FillRect(mem, &rc, g_brBg);

    GdipCreateFromHDC(mem, &g);
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(g, PixelOffsetModeHighQuality);

    /* 右侧面板 */
    draw_card(g, &g_panelRect, (float)S(16), C_PANEL, C_PANEL_B, 1.0f);

    /* 立绘（带果冻缩放） */
    if (g_img && g_imgW > 0) {
        int bw = g_imgHit.right - g_imgHit.left;
        int bh = g_imgHit.bottom - g_imgHit.top;
        int w = (int)(bw * g_sx);
        int h = (int)(bh * g_sy);
        int cx = (g_imgHit.left + g_imgHit.right) / 2;
        int x = cx - w / 2;
        int y = g_imgHit.bottom - h;

        GdipSetInterpolationMode(g, InterpolationModeHighQualityBicubic);
        GdipSetPixelOffsetMode(g, PixelOffsetModeHighQuality);
        GdipDrawImageRectI(g, g_img, x, y, w, h);
    }

    GdipFlush(g, FlushIntentionSync);
    GdipDeleteGraphics(g);

    /* 底部提示 */
    {
        RECT t = g_panelRect;
        HGDIOBJ old = SelectObject(mem, g_fontMeta);
        t.top = g_panelRect.bottom - S(34);
        t.bottom = t.top + S(20);
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, C_TEXT2);
        DrawTextW(mem, L"点我一下", -1, &t, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, old);
    }

    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldbmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static HWND mkbtn(HWND parent, const WCHAR *text, int id, int style)
{
    HWND b = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                             0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, g_inst, NULL);
    SendMessageW(b, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
    return b;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        {
            HDC screen = GetDC(NULL);
            g_scale = GetDeviceCaps(screen, LOGPIXELSY) / 96.0;
            ReleaseDC(NULL, screen);
        }
        g_brBg = CreateSolidBrush(C_BG);
        update_fonts();

        g_hStatus = CreateWindowExW(0, L"STATIC", L"正在扫描进程...",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATUS, g_inst, NULL);
        SendMessageW(g_hStatus, WM_SETFONT, (WPARAM)g_fontUI, TRUE);

        g_hList = CreateWindowExW(0, LIST_CLASS, NULL,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
            0, 0, 10, 10, hwnd, (HMENU)IDC_LIST, g_inst, NULL);

        g_hBtn[0] = mkbtn(hwnd, L"刷新列表", IDC_REFRESH, BS_PUSHBUTTON);
        g_hBtn[1] = mkbtn(hwnd, L"隐藏所选", IDC_HIDE, BS_PUSHBUTTON);
        g_hBtn[2] = mkbtn(hwnd, L"恢复所选", IDC_SHOW, BS_PUSHBUTTON);
        g_hBtn[3] = mkbtn(hwnd, L"全部恢复", IDC_SHOWALL, BS_PUSHBUTTON);
        g_hBtn[4] = mkbtn(hwnd, L"退出", IDC_QUIT, BS_PUSHBUTTON);
        g_hInvert = mkbtn(hwnd, L"反转模式", IDC_INVERT, BS_AUTOCHECKBOX);

        g_img = load_png_resource(IDR_LILITH);
        if (g_img) {
            UINT w = 0, h = 0;
            GdipGetImageWidth(g_img, &w);
            GdipGetImageHeight(g_img, &h);
            g_imgW = (int)w;
            g_imgH = (int)h;
        }

        layout(hwnd);
        refresh_items();
        set_status(L"共 %d 个进程 · 双击卡片可隐藏 / 恢复", g_nitems);
        {
            WCHAR env[8];
            if (GetEnvironmentVariableW(L"NMC2_NOCLOAK", env, COUNT_OF(env)) == 0) {
                if (!pSetWDA) {
                    HMODULE u = GetModuleHandleW(L"user32.dll");
                    if (u) pSetWDA = (BOOL (WINAPI *)(HWND, DWORD))GetProcAddress(u, "SetWindowDisplayAffinity");
                }
                if (pSetWDA && !pSetWDA(hwnd, WDA_EXCLUDEFROMCAPTURE))
                    pSetWDA(hwnd, WDA_MONITOR);
            }
        }
        return 0;

    case WM_SIZE:
        layout(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = S(760);
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = S(520);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)g_brBg;

    case WM_PAINT:
        paint_main(hwnd);
        return 0;

    case WM_TIMER:
        if (wp == TIMER_JELLY) { step_jelly(); return 0; }
        if (wp == TIMER_SCAN) {
            int before = g_nitems;
            invert_scan();
            if (g_nitems != before) refresh_items();
            return 0;
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&g_panelRect, pt)) {
            start_jelly();
            return 0;
        }
        break;
    }

    case WM_SETCURSOR: {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        if (PtInRect(&g_panelRect, pt)) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_REFRESH:
            refresh_items();
            set_status(L"共 %d 个进程 · 双击卡片可隐藏 / 恢复", g_nitems);
            break;
        case IDC_HIDE:
            if (g_invert && selected_pid()) { del_exempt(selected_pid()); }
            do_hide(selected_pid());
            refresh_items();
            InvalidateRect(g_hList, NULL, FALSE);
            break;
        case IDC_SHOW:
            if (g_invert) { add_exempt(selected_pid()); }
            do_show(selected_pid());
            refresh_items();
            InvalidateRect(g_hList, NULL, FALSE);
            break;
        case IDC_SHOWALL:
            if (g_invert) {
                SendMessageW(g_hInvert, BM_SETCHECK, BST_UNCHECKED, 0);
                leave_invert(1);
            } else {
                restore_all();
                set_status(L"已恢复本程序隐藏过的全部窗口");
            }
            refresh_items();
            InvalidateRect(g_hList, NULL, FALSE);
            break;
        case IDC_INVERT:
            if (SendMessageW(g_hInvert, BM_GETCHECK, 0, 0) == BST_CHECKED) enter_invert();
            else leave_invert(1);
            break;
        case IDC_QUIT:
            DestroyWindow(hwnd);
            break;
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_JELLY);
        KillTimer(hwnd, TIMER_SCAN);
        restore_all();
        if (g_img) { GdipDisposeImage(g_img); g_img = NULL; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int run_gui(void)
{
    WNDCLASSEXW wc;
    MSG msg;
    int dpi;

    SetProcessDPIAware();
    dpi = GetDeviceCaps(GetDC(NULL), LOGPIXELSY);
    g_scale = dpi / 96.0;

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = list_proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = LIST_CLASS;
    RegisterClassExW(&wc);

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"NoMoreCapture2Class";
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    if (!RegisterClassExW(&wc)) return 1;

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, APP_NAME L" - 按进程隐藏窗口",
                             WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, S(880), S(600),
                             NULL, NULL, g_inst, NULL);
    if (!g_hwnd) return 1;

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

/* ---------- 自检用：品红窗口 ---------- */
static LRESULT CALLBACK demo_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ERASEBKGND: {
        HDC dc = (HDC)w;
        RECT r;
        HBRUSH b;
        GetClientRect(h, &r);
        b = CreateSolidBrush(RGB(255, 0, 255));
        FillRect(dc, &r, b);
        DeleteObject(b);
        return 1;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static int run_demo(void)
{
    WNDCLASSEXW wc;
    MSG msg;
    HWND h;
    WCHAR buf[128];

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = demo_proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"NoMoreCapture2Demo";
    RegisterClassExW(&wc);

    h = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"NMC Demo (magenta)",
                        WS_OVERLAPPEDWINDOW, 300, 300, 420, 300,
                        NULL, NULL, g_inst, NULL);
    if (!h) return 1;
    ShowWindow(h, SW_SHOW);
    SetWindowPos(h, HWND_TOPMOST, 300, 300, 420, 300, SWP_SHOWWINDOW | SWP_NOACTIVATE);

    _snwprintf(buf, COUNT_OF(buf), L"[demo] pid=%lu hwnd=0x%llx\r\n",
               (unsigned long)GetCurrentProcessId(), (unsigned long long)(ULONG_PTR)h);
    con_open();
    con_out(buf);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

/* ---------- 命令行 ---------- */
static BOOL parse_pid_arg(const WCHAR *a, DWORD *pid)
{
    WCHAR *end = NULL;
    unsigned long v;
    if (!a || !*a) return FALSE;
    v = wcstoul(a, &end, 10);
    if (end && *end == 0 && v > 0) { *pid = (DWORD)v; return TRUE; }
    return FALSE;
}

static DWORD resolve_target(const WCHAR *a)
{
    DWORD pid = 0;
    int i;

    if (parse_pid_arg(a, &pid)) return pid;
    {
        WCHAR want[MAX_EXE];
        const WCHAR *dot;
        wcsncpy(want, a, MAX_EXE - 1);
        want[MAX_EXE - 1] = 0;
        dot = wcsrchr(want, L'.');
        if (!dot) wcsncat(want, L".exe", MAX_EXE - wcslen(want) - 1);

        g_nitems = 0;
        EnumWindows(enum_collect, 0);
        for (i = 0; i < g_nitems; i++)
            if (_wcsicmp(g_items[i].exe, want) == 0) return g_items[i].pid;
        if (wcslen(want) > 4) {
            size_t n = wcslen(want) - 4;
            for (i = 0; i < g_nitems; i++)
                if (_wcsnicmp(g_items[i].exe, want, n) == 0) return g_items[i].pid;
        }
    }
    return 0;
}

static void cli_list(void)
{
    WCHAR line[512];
    int i;

    g_nitems = 0;
    EnumWindows(enum_collect, 0);
    qsort(g_items, g_nitems, sizeof(PROC_ITEM), cmp_item);

    con_line(L"PID\t窗口数\t进程\t主窗口标题");
    for (i = 0; i < g_nitems; i++) {
        _snwprintf(line, COUNT_OF(line), L"%lu\t%d\t%s\t%s\r\n",
                   (unsigned long)g_items[i].pid, g_items[i].count,
                   g_items[i].exe, g_items[i].title);
        con_out(line);
    }
}

static void usage(void)
{
    con_line(L"NoMoreCapture2 - 按进程隐藏窗口（防截屏 / 防录屏）");
    con_line(L"");
    con_line(L"  NoMoreCapture2.exe                    打开图形界面");
    con_line(L"  NoMoreCapture2.exe --list             列出有可见窗口的进程");
    con_line(L"  NoMoreCapture2.exe --hide <pid|exe>   隐藏该进程的窗口");
    con_line(L"  NoMoreCapture2.exe --show <pid|exe>   恢复该进程的窗口");
    con_line(L"  NoMoreCapture2.exe --demo             品红测试窗口（自检）");
    con_line(L"  NoMoreCapture2.exe --help             显示本帮助");
}

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    int argc = 0;
    WCHAR **argv;
    (void)prev;
    (void)show;
    (void)cmdline;
    g_inst = inst;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 0;

    if (argc >= 2 && argv[1][0] == L'-') {
        con_open();
        if (!_wcsicmp(argv[1], L"--help") || !_wcsicmp(argv[1], L"-h")) { usage(); return 0; }
        if (!_wcsicmp(argv[1], L"--list")) { cli_list(); return 0; }
        if (!_wcsicmp(argv[1], L"--demo")) return run_demo();
        if (!_wcsicmp(argv[1], L"--inject") && argc >= 5) {
            DWORD pid = (DWORD)wcstoul(argv[2], NULL, 10);
            HWND hwnd = (HWND)(ULONG_PTR)_wcstoui64(argv[3], NULL, 0);
            DWORD aff = (DWORD)wcstoul(argv[4], NULL, 0);
            (void)pid;
            return set_affinity(hwnd, aff) ? 0 : 1;
        }
        if (!_wcsicmp(argv[1], L"--set") && argc >= 4) {
            DWORD pid = resolve_target(argv[2]);
            DWORD aff = (DWORD)wcstoul(argv[3], NULL, 0);
            int ok = 0, fail = 0;
            WCHAR line[256];
            if (!pid) { con_line(L"找不到该进程（试试 --list）"); return 2; }
            apply_pid(pid, aff, &ok, &fail);
            _snwprintf(line, COUNT_OF(line), L"set 0x%lX (PID %lu)：成功 %d，失败 %d\r\n",
                       (unsigned long)aff, (unsigned long)pid, ok, fail);
            con_out(line);
            return ok ? 0 : 1;
        }
        if ((!_wcsicmp(argv[1], L"--hide") || !_wcsicmp(argv[1], L"--show")) && argc >= 3) {
            DWORD pid = resolve_target(argv[2]);
            DWORD aff = _wcsicmp(argv[1], L"--hide") ? WDA_NONE : WDA_EXCLUDEFROMCAPTURE;
            int ok = 0, fail = 0;
            WCHAR exe[MAX_EXE] = L"?", line[256];

            if (!pid) { con_line(L"找不到该进程（试试 --list）"); return 2; }
            proc_exe_name(pid, exe, MAX_EXE);
            if (is_critical_proc(exe)) {
                _snwprintf(line, COUNT_OF(line), L"拒绝操作系统关键进程：%s\r\n", exe);
                con_out(line);
                return 3;
            }
            apply_pid(pid, aff, &ok, &fail);
            if (aff && !ok && fail) {
                int ok2 = 0, fail2 = 0;
                apply_pid(pid, WDA_MONITOR, &ok2, &fail2);
                if (ok2) { ok = ok2; fail = fail2; }
            }
            _snwprintf(line, COUNT_OF(line), L"%s %s (PID %lu)：成功 %d，失败 %d\r\n",
                       aff ? L"隐藏" : L"恢复", exe, (unsigned long)pid, ok, fail);
            con_out(line);
            return ok ? 0 : 1;
        }
        usage();
        return 0;
    }

    {
        GdiplusStartupInput gsi;
        memset(&gsi, 0, sizeof(gsi));
        gsi.GdiplusVersion = 1;
        if (GdiplusStartup(&g_gpToken, &gsi, NULL) != Ok) return 1;
        {
            int rc = run_gui();
            GdiplusShutdown(g_gpToken);
            return rc;
        }
    }
}
