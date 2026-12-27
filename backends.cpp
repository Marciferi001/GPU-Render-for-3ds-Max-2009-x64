/**********************************************************************
    backends.cpp - files, the GPU selection and the other per-PC settings
 **********************************************************************/
#include "backends.h"

GpuBridge gGpu;

// The plugin's folder (with the trailing backslash).
// The real Windows version (GetVersionEx says 6.2 on Windows 10/11 to
// programs without a manifest for them). Numbers only; the service-pack
// text stays as GetVersionEx gave it.
void GrRealVersion(OSVERSIONINFOEX& os)
{
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOEXW*);
    RtlGetVersionFn fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOEXW w;
    memset(&w, 0, sizeof(w));
    w.dwOSVersionInfoSize = sizeof(w);
    if (fn && fn(&w) == 0)
    {
        os.dwMajorVersion = w.dwMajorVersion; os.dwMinorVersion = w.dwMinorVersion; os.dwBuildNumber = w.dwBuildNumber;
    }
}

TSTR GrPluginDir()
{
    TCHAR path[MAX_PATH];
    DWORD n = GetModuleFileName(hInstance, path, MAX_PATH);
    while (n > 0 && path[n - 1] != _T('\\')) n--;
    path[n] = 0;
    return TSTR(path);
}

// A path as a char string (the scene file functions are char-only).
std::string GrNarrow(const TCHAR* t)
{
#ifdef _UNICODE
    char buf[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, t, -1, buf, sizeof(buf), NULL, NULL);
    return std::string(buf);
#else
    return std::string(t);
#endif
}

// GPURender.saveScene "<file>": the next render also writes its exported
// scene and settings there (a .grs file for grtest.exe), then forgets it.
TSTR gSaveScenePath;

// Which GPUs render: bit i = CUDA device i, 0 = all. Saved per machine (not
// with the scene, which may move to a PC with other cards) in
// plugcfg\gpurender.ini, [GPUs] use = all | 0,2,...
static unsigned gDevMask = 0u;
static bool gDevMaskRead = false;

// The kept state of a stopped render (progress.h), and its file.
GrProgress gProgress;
std::string GrProgressFile()
{
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    return n > 0 && n < MAX_PATH - 40 ? std::string(tmp) + "gpurender_progress.bin" : std::string();
}

// Internal testing: the shared folder of a PC that renders for this one
// (remote.h); empty = off, as in the release.
std::string GrRemoteFolder()
{
    TCHAR buf[MAX_PATH] = { 0 };
    GetPrivateProfileString(_T("Remote"), _T("folder"), _T(""), buf, MAX_PATH, GrIniPath().data());
    std::string s = GrNarrow(buf);
    while (!s.empty() && s[s.size() - 1] == '\\') s.erase(s.size() - 1);
    return s;
}

TSTR GrIniPath()
{
    TSTR p = GetCOREInterface()->GetDir(APP_PLUGCFG_DIR);
    p += _T("\\gpurender.ini");
    return p;
}

// "all" -> 0; "0,2" -> bits 0 and 2; ",cpu" adds the CPU (cpu = true). False if a
// part is not a number 0..31, "all" or "cpu", or no GPU is named.
bool GrParseDevices(const TCHAR* text, unsigned& mask, bool& cpu)
{
    TSTR t(text ? text : _T(""));
    unsigned m = 0u;
    bool all = t.Length() == 0, c = false;
    const TCHAR* p = t.data();
    while (*p)
    {
        while (*p == _T(' ') || *p == _T(',')) p++;
        if (!*p) break;
        if (_tcsnicmp(p, _T("all"), 3) == 0) { all = true; p += 3; continue; }
        if (_tcsnicmp(p, _T("cpu"), 3) == 0) { c = true; p += 3; continue; }
        if (*p < _T('0') || *p > _T('9')) return false;
        int v = 0;
        while (*p >= _T('0') && *p <= _T('9')) v = v * 10 + (*p++ - _T('0'));
        if (v > 31) return false;
        m |= 1u << v;
    }
    if (!all && m == 0u) return false;
    mask = all ? 0u : m;
    cpu = c;
    return true;
}

bool gDevCpu = false;      // the CPU joins the GPUs (work queue)

unsigned GrDevMask()
{
    if (!gDevMaskRead)
    {
        gDevMaskRead = true;
        TCHAR buf[128] = { 0 };
        GetPrivateProfileString(_T("GPUs"), _T("use"), _T("all"), buf, 128, GrIniPath().data());
        unsigned m = 0u;
        bool c = false;
        if (GrParseDevices(buf, m, c)) { gDevMask = m; gDevCpu = c; }
    }
    return gDevMask;
}

TSTR GrDevText(unsigned m, bool cpu)
{
    TSTR v;
    if (m == 0u) v = _T("all");
    else for (int d = 0; d < 32; d++) if ((m >> d) & 1u)
    {
        TSTR one; one.printf(_T("%s%d"), v.Length() ? _T(",") : _T(""), d); v += one;
    }
    if (cpu) v += _T(",cpu");
    return v;
}

void GrSetDevMask(unsigned m, bool cpu)
{
    gDevMask = m; gDevCpu = cpu; gDevMaskRead = true;
    TSTR v = GrDevText(m, cpu);
    WritePrivateProfileString(_T("GPUs"), _T("use"), v.data(), GrIniPath().data());
}
