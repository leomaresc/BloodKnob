#include <math.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <string.h>
#include <wchar.h>

typedef unsigned int bk_u32;
typedef unsigned long long bk_u64;
typedef int bk_i32;

static const GUID bk_CLSID_MMDeviceEnumerator = {0xBCDE0395,0xE52F,0x467C,{0x8E,0x3D,0xC4,0x57,0x92,0x91,0x69,0x2E}};
static const GUID bk_IID_IMMDeviceEnumerator = {0xA95664D2,0x9614,0x4F35,{0xA7,0x46,0xDE,0x8D,0xB6,0x36,0x17,0xE6}};
static const GUID bk_IID_IAudioEndpointVolume = {0x5CDF2C82,0x841E,0x4546,{0x97,0x22,0x0C,0xF7,0x40,0x78,0x22,0x9A}};
static const GUID bk_IID_IAudioSessionManager2 = {0x77AA99A0,0x1BD6,0x484F,{0x8B,0xC7,0x2C,0x65,0x4C,0x9A,0x9B,0x6F}};
static const GUID bk_IID_IAudioSessionControl2 = {0xBFB7FF88,0x7239,0x4FC9,{0x8F,0xA2,0x07,0xC9,0x50,0xBE,0x9C,0x6D}}; /* SDK: audiopolicy.h IID_IAudioSessionControl2 */
static const GUID bk_IID_ISimpleAudioVolume = {0x87CE5498,0x68D6,0x44E5,{0x92,0x15,0x6D,0xA4,0x7E,0xF8,0x83,0xD8}}; /* SDK: Audioclient.h IID_ISimpleAudioVolume */

unsigned long long bk_tick_ms(void) { return (unsigned long long)GetTickCount64(); }

static HANDLE bk_event;
static INIT_ONCE bk_event_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK bk_make_event(PINIT_ONCE o, PVOID p, PVOID *ctx) { (void)o; (void)p; (void)ctx; bk_event = CreateEventW(NULL, FALSE, FALSE, NULL); return TRUE; }
static HANDLE bk_get_event(void) { InitOnceExecuteOnce(&bk_event_once, bk_make_event, NULL, NULL); return bk_event; }

#define BK_EV_UP 1
#define BK_EV_DOWN 2
#define BK_EV_PRESS_DOWN 3
#define BK_EV_PRESS_UP 4
#define BK_EV_TRAY_CONFIG 100
#define BK_EV_TRAY_EXIT 101
#define BK_EV_TRAY_RESTART 102

static SRWLOCK bk_q_lock = SRWLOCK_INIT;
static unsigned long long bk_queue[128];
static unsigned bk_q_head, bk_q_tail, bk_q_count;
static void bk_enqueue(unsigned code) {
  unsigned long long tick = (unsigned long long)GetTickCount64();
  unsigned long long packed = ((unsigned long long)(unsigned int)tick << 32) | (unsigned long long)(unsigned int)code;
  AcquireSRWLockExclusive(&bk_q_lock);
  if (bk_q_count < 128) { bk_queue[bk_q_tail] = packed; bk_q_tail = (bk_q_tail + 1) % 128; bk_q_count++; }
  ReleaseSRWLockExclusive(&bk_q_lock);
  HANDLE e = bk_get_event();
  if (e) SetEvent(e);
}
static int bk_queue_has(void) { int has; AcquireSRWLockShared(&bk_q_lock); has = bk_q_count > 0; ReleaseSRWLockShared(&bk_q_lock); return has; }
unsigned long long bk_next_event_packed(void) {
  unsigned long long v = 0;
  AcquireSRWLockExclusive(&bk_q_lock);
  if (bk_q_count) { v = bk_queue[bk_q_head]; bk_q_head = (bk_q_head + 1) % 128; bk_q_count--; }
  ReleaseSRWLockExclusive(&bk_q_lock);
  return v;
}
int bk_wait_event(int timeout_ms) {
  HANDLE e = bk_get_event();
  unsigned long long deadline = timeout_ms < 0 ? 0 : bk_tick_ms() + (unsigned long long)timeout_ms;
  for (;;) {
    if (bk_queue_has()) return 1;
    DWORD wait_ms;
    if (timeout_ms < 0) wait_ms = INFINITE;
    else { unsigned long long now = bk_tick_ms(); if (now >= deadline) return bk_queue_has(); wait_ms = (DWORD)(deadline - now); }
    if (!e) { if (timeout_ms < 0) return bk_queue_has(); Sleep(wait_ms < 1 ? 1 : wait_ms); continue; }
    DWORD r = WaitForSingleObject(e, wait_ms);
    if (r == WAIT_OBJECT_0) continue;
    return bk_queue_has();
  }
}

static HANDLE bk_mutex;
int bk_single_instance(void) {
  if (bk_mutex) return 1;
  bk_mutex = CreateMutexW(NULL, FALSE, L"BloodKnob_SingleInstance");
  if (!bk_mutex) return 1;
  return GetLastError() == ERROR_ALREADY_EXISTS ? 0 : 1;
}

static volatile LONG bk_hook_alive_flag;
static HHOOK bk_hhook;
static HANDLE bk_hook_thread;
static DWORD bk_hook_tid;
static int bk_vk_up, bk_vk_down, bk_vk_press;
static int bk_press_down;
static LRESULT CALLBACK bk_hook_proc(int nCode, WPARAM wParam, LPARAM lParam) {
  if (nCode != HC_ACTION || !lParam) return CallNextHookEx(bk_hhook, nCode, wParam, lParam);
  KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lParam;
  DWORD vk = k->vkCode;
  int up = (k->flags & LLKHF_UP) != 0 || wParam == WM_KEYUP || wParam == WM_SYSKEYUP;
  if (bk_vk_press && vk == (DWORD)bk_vk_press) {
    if (!up) { if (!bk_press_down) { bk_press_down = 1; bk_enqueue(BK_EV_PRESS_DOWN); } }
    else { bk_press_down = 0; bk_enqueue(BK_EV_PRESS_UP); }
    return 1;
  }
  if (bk_vk_up && vk == (DWORD)bk_vk_up) { if (!up) bk_enqueue(BK_EV_UP); return 1; }
  if (bk_vk_down && vk == (DWORD)bk_vk_down) { if (!up) bk_enqueue(BK_EV_DOWN); return 1; }
  return CallNextHookEx(bk_hhook, nCode, wParam, lParam);
}
static DWORD WINAPI bk_hook_thread_proc(LPVOID arg) {
  (void)arg;
  bk_hook_tid = GetCurrentThreadId();
  bk_hhook = SetWindowsHookExW(WH_KEYBOARD_LL, bk_hook_proc, GetModuleHandleW(NULL), 0);
  if (!bk_hhook) { InterlockedExchange(&bk_hook_alive_flag, 0); return 0; }
  InterlockedExchange(&bk_hook_alive_flag, 1);
  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  UnhookWindowsHookEx(bk_hhook);
  bk_hhook = NULL;
  InterlockedExchange(&bk_hook_alive_flag, 0);
  return 0;
}
void bk_hook_start(int vkUp, int vkDown, int vkPress) {
  bk_get_event();
  if (bk_hook_thread && bk_hook_alive_flag) return;
  if (bk_hook_thread) { CloseHandle(bk_hook_thread); bk_hook_thread = NULL; }
  bk_vk_up = vkUp; bk_vk_down = vkDown; bk_vk_press = vkPress; bk_press_down = 0; bk_hook_tid = 0;
  InterlockedExchange(&bk_hook_alive_flag, 0);
  bk_hook_thread = CreateThread(NULL, 0, bk_hook_thread_proc, NULL, 0, NULL);
}
int bk_hook_alive(void) { return bk_hook_alive_flag && bk_hhook != NULL; }
void bk_hook_stop(void) {
  if (!bk_hook_thread) return;
  if (bk_hook_tid) PostThreadMessageW(bk_hook_tid, WM_QUIT, 0, 0);
  WaitForSingleObject(bk_hook_thread, 2000);
  CloseHandle(bk_hook_thread);
  bk_hook_thread = NULL; bk_hook_tid = 0; bk_hhook = NULL;
  InterlockedExchange(&bk_hook_alive_flag, 0);
}

static void bk_exe_path(wchar_t *buf, DWORD cap) { buf[0] = 0; if (cap) GetModuleFileNameW(NULL, buf, cap); }
void bk_open_config(void) {
  wchar_t exe[1024]; bk_exe_path(exe, 1024);
  if (exe[0]) ShellExecuteW(NULL, L"open", exe, L"--config", NULL, SW_SHOWNORMAL);
}
void bk_relaunch_self(void) {
  wchar_t exe[1024]; bk_exe_path(exe, 1024);
  if (!exe[0]) return;
  wchar_t cmd[2048];
  cmd[0] = '"';
  size_t n = wcslen(exe);
  if (n + 3 >= 2048) return;
  memcpy(cmd + 1, exe, n * sizeof(wchar_t));
  cmd[1 + n] = '"'; cmd[2 + n] = 0;
  STARTUPINFOW si; PROCESS_INFORMATION pi;
  memset(&si, 0, sizeof(si)); si.cb = sizeof(si); memset(&pi, 0, sizeof(pi));
  if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}

int bk_autostart_get(void) {
  HKEY h = NULL;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &h) != ERROR_SUCCESS) return 0;
  wchar_t buf[1024]; DWORD sz = sizeof(buf); DWORD type = 0;
  LONG r = RegQueryValueExW(h, L"BloodKnob", NULL, &type, (LPBYTE)buf, &sz);
  RegCloseKey(h);
  return r == ERROR_SUCCESS ? 1 : 0;
}
int bk_autostart_set(int on) {
  HKEY h = NULL;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &h) != ERROR_SUCCESS) {
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL, 0, KEY_SET_VALUE, NULL, &h, NULL) != ERROR_SUCCESS) return 0;
  }
  int ok = 0;
  if (on) {
    wchar_t exe[1024]; bk_exe_path(exe, 1024);
    wchar_t val[2048]; size_t n = wcslen(exe);
    if (n && n + 3 < 2048) { val[0]='"'; memcpy(val+1, exe, n*sizeof(wchar_t)); val[1+n]='"'; val[2+n]=0; ok = RegSetValueExW(h, L"BloodKnob", 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val)+1)*sizeof(wchar_t))) == ERROR_SUCCESS; }
  } else {
    LONG r = RegDeleteValueW(h, L"BloodKnob");
    ok = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND);
  }
  RegCloseKey(h);
  return ok;
}

typedef struct { DWORD pid; wchar_t name[256]; wchar_t path[512]; HICON icon; ISimpleAudioVolume *vol; } BkSess;
#define BK_MAX_SESS 256
static BkSess bk_sess[BK_MAX_SESS];
static int bk_sess_count;
static IAudioEndpointVolume *bk_master_vol;
static _Thread_local int bk_com_done;
static void bk_com_init(void) {
  if (bk_com_done) return;
  HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  (void)hr;
  bk_com_done = 1;
}
static void bk_release_snapshot(void) {
  for (int i = 0; i < bk_sess_count; i++) { if (bk_sess[i].vol) { ISimpleAudioVolume_Release(bk_sess[i].vol); bk_sess[i].vol = NULL; } if (bk_sess[i].icon) { DestroyIcon(bk_sess[i].icon); bk_sess[i].icon = NULL; } bk_sess[i].pid = 0; bk_sess[i].name[0] = 0; bk_sess[i].path[0] = 0; }
  bk_sess_count = 0;
  if (bk_master_vol) { IAudioEndpointVolume_Release(bk_master_vol); bk_master_vol = NULL; }
}
static int bk_total_count(void) { return (bk_master_vol ? 1 : 0) + bk_sess_count; }
static int bk_resolve(int idx, int *is_master, int *app_idx) {
  if (idx < 0) return 0;
  if (bk_master_vol) { if (idx == 0) { *is_master = 1; *app_idx = -1; return 1; } idx--; }
  if (idx < bk_sess_count) { *is_master = 0; *app_idx = idx; return 1; }
  return 0;
}
static void bk_capitalize(wchar_t *s) { if (s[0] >= L'a' && s[0] <= L'z') s[0] = (wchar_t)(s[0] - L'a' + L'A'); }
static void bk_name_for_pid(DWORD pid, wchar_t *out, DWORD cap, const wchar_t *fallback, wchar_t *path_out, DWORD path_cap) {
  out[0] = 0;
  wchar_t path[1024]; DWORD sz = 1024;
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (h) { if (QueryFullProcessImageNameW(h, 0, path, &sz)) path[sz] = 0; else path[0] = 0; CloseHandle(h); }
  if (path_out && path_cap > 1) { wcsncpy_s(path_out, path_cap, path[0] ? path : L"", _TRUNCATE); }
  else path[0] = 0;
  const wchar_t *base = path;
  for (const wchar_t *p = path; *p; p++) if (*p == L'\\' || *p == L'/') base = p + 1;
  size_t len = wcslen(base);
  if (len >= 4) { const wchar_t *e = base + len - 4; if (e[0]==L'.' && (e[1]==L'e'||e[1]==L'E') && (e[2]==L'x'||e[2]==L'X') && (e[3]==L'e'||e[3]==L'E')) len -= 4; }
  if (len && cap > 1) { size_t c = len < cap - 1 ? len : cap - 1; memcpy(out, base, c*sizeof(wchar_t)); out[c]=0; bk_capitalize(out); return; }
  if (fallback && fallback[0]) { wcsncpy_s(out, cap, fallback, _TRUNCATE); bk_capitalize(out); return; }
  wcsncpy_s(out, cap, L"Unknown", _TRUNCATE);
}
static int bk_pid_seen(DWORD pid) { for (int i = 0; i < bk_sess_count; i++) if (bk_sess[i].pid == pid) return 1; return 0; }
int bk_audio_refresh(void) {
  bk_com_init();
  bk_release_snapshot();
  IMMDeviceEnumerator *en = NULL;
  if (FAILED(CoCreateInstance(&bk_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &bk_IID_IMMDeviceEnumerator, (void **)&en)) || !en) return bk_total_count();
  IMMDevice *dev = NULL;
  if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eMultimedia, &dev)) && dev) {
    void *p = NULL;
    if (SUCCEEDED(IMMDevice_Activate(dev, &bk_IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, &p))) bk_master_vol = (IAudioEndpointVolume *)p;
    IAudioSessionManager2 *mgr = NULL; p = NULL;
    if (SUCCEEDED(IMMDevice_Activate(dev, &bk_IID_IAudioSessionManager2, CLSCTX_ALL, NULL, &p))) mgr = (IAudioSessionManager2 *)p;
    if (mgr) {
      IAudioSessionEnumerator *sen = NULL;
      if (SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(mgr, &sen)) && sen) {
        int cnt = 0;
        if (SUCCEEDED(IAudioSessionEnumerator_GetCount(sen, &cnt))) {
          DWORD own = GetCurrentProcessId();
          for (int i = 0; i < cnt && bk_sess_count < BK_MAX_SESS; i++) {
            IAudioSessionControl *sc = NULL;
            if (FAILED(IAudioSessionEnumerator_GetSession(sen, i, &sc)) || !sc) continue;
            IAudioSessionControl2 *sc2 = NULL;
            if (FAILED(IUnknown_QueryInterface(sc, &bk_IID_IAudioSessionControl2, (void **)&sc2)) || !sc2) { IAudioSessionControl_Release(sc); continue; }
            DWORD pid = 0;
            if (FAILED(IAudioSessionControl2_GetProcessId(sc2, &pid)) || pid == 0 || pid == own || bk_pid_seen(pid)) { IAudioSessionControl2_Release(sc2); IAudioSessionControl_Release(sc); continue; }
            ISimpleAudioVolume *vol = NULL;
            IUnknown_QueryInterface(sc, &bk_IID_ISimpleAudioVolume, (void **)&vol);
            PWSTR disp = NULL;
            IAudioSessionControl_GetDisplayName(sc, &disp);
            BkSess *s = &bk_sess[bk_sess_count];
            s->pid = pid; s->vol = vol;
            bk_name_for_pid(pid, s->name, 256, disp, s->path, 512);
            if (disp) CoTaskMemFree(disp);
            bk_sess_count++;
            IAudioSessionControl2_Release(sc2);
            IAudioSessionControl_Release(sc);
          }
        }
        IAudioSessionEnumerator_Release(sen);
      }
      IAudioSessionManager2_Release(mgr);
    }
    IMMDevice_Release(dev);
  }
  IMMDeviceEnumerator_Release(en);
  return bk_total_count();
}
int bk_audio_pid(int idx) { int m, a; if (!bk_resolve(idx, &m, &a)) return -1; return m ? 0 : (int)bk_sess[a].pid; }
static int bk_clamp_permille(float f) { long v = lroundf(f * 1000.0f); if (v < 0) v = 0; if (v > 1000) v = 1000; return (int)v; }
int bk_audio_volume(int idx) {
  int m, a; if (!bk_resolve(idx, &m, &a)) return -1;
  if (m) { float f = 0; if (!bk_master_vol || FAILED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(bk_master_vol, &f))) return -1; return bk_clamp_permille(f); }
  ISimpleAudioVolume *v = bk_sess[a].vol; float f = 0;
  if (!v || FAILED(ISimpleAudioVolume_GetMasterVolume(v, &f))) return -1;
  return bk_clamp_permille(f);
}
int bk_audio_mute(int idx) {
  int m, a; if (!bk_resolve(idx, &m, &a)) return -1;
  BOOL b = FALSE;
  if (m) { if (!bk_master_vol || FAILED(IAudioEndpointVolume_GetMute(bk_master_vol, &b))) return -1; return b ? 1 : 0; }
  ISimpleAudioVolume *v = bk_sess[a].vol;
  if (!v || FAILED(ISimpleAudioVolume_GetMute(v, &b))) return -1;
  return b ? 1 : 0;
}
int bk_audio_name(int idx, unsigned char *buf, int cap) {
  if (!buf || cap <= 0) return 0;
  int m, a; if (!bk_resolve(idx, &m, &a)) return 0;
  const wchar_t *name = m ? L"Master" : bk_sess[a].name;
  int need = WideCharToMultiByte(CP_UTF8, 0, name, -1, NULL, 0, NULL, NULL);
  if (need <= 1) return 0;
  int bytes = need - 1;
  int write = bytes < cap ? bytes : cap;
  unsigned char tmp[1024];
  if (need > (int)sizeof(tmp)) return 0;
  if (WideCharToMultiByte(CP_UTF8, 0, name, -1, (char *)tmp, need, NULL, NULL) <= 0) return 0;
  memcpy(buf, tmp, (size_t)write);
  return write;
}
int bk_audio_find_pid(unsigned int pid) {
  if (pid == 0 && bk_master_vol) return 0;
  int base = bk_master_vol ? 1 : 0;
  for (int i = 0; i < bk_sess_count; i++) if (bk_sess[i].pid == pid) return base + i;
  return -1;
}
static int bk_clamp_in(int v) { return v < 0 ? 0 : (v > 1000 ? 1000 : v); }
int bk_audio_set_volume_pid(unsigned int pid, int permille) {
  permille = bk_clamp_in(permille);
  float f = (float)permille / 1000.0f;
  int idx = bk_audio_find_pid(pid);
  if (idx < 0) { bk_audio_refresh(); idx = bk_audio_find_pid(pid); if (idx < 0) return 0; }
  int m, a; if (!bk_resolve(idx, &m, &a)) return 0;
  if (m) return bk_master_vol && SUCCEEDED(IAudioEndpointVolume_SetMasterVolumeLevelScalar(bk_master_vol, f, NULL)) ? 1 : 0;
  ISimpleAudioVolume *v = bk_sess[a].vol;
  if (!v) return 0;
  if (FAILED(ISimpleAudioVolume_SetMasterVolume(v, f, NULL))) return 0;
  if (permille > 0) ISimpleAudioVolume_SetMute(v, FALSE, NULL);
  return 1;
}
int bk_audio_set_mute_pid(unsigned int pid, int mute) {
  int idx = bk_audio_find_pid(pid);
  if (idx < 0) { bk_audio_refresh(); idx = bk_audio_find_pid(pid); if (idx < 0) return 0; }
  int m, a; if (!bk_resolve(idx, &m, &a)) return 0;
  BOOL b = mute ? TRUE : FALSE;
  if (m) return bk_master_vol && SUCCEEDED(IAudioEndpointVolume_SetMute(bk_master_vol, b, NULL)) ? 1 : 0;
  ISimpleAudioVolume *v = bk_sess[a].vol;
  return v && SUCCEEDED(ISimpleAudioVolume_SetMute(v, b, NULL)) ? 1 : 0;
}

static HICON bk_app_icon(void) {
  static HICON cached;
  if (cached) return cached;
  const int S = 32;
  BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = S; bi.bmiHeader.biHeight = -S;
  bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
  void *bits = NULL;
  HBITMAP bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
  if (!bmp || !bits) return NULL;
  memset(bits, 0, (size_t)S * S * 4);
  HDC dc = CreateCompatibleDC(NULL);
  HGDIOBJ old = SelectObject(dc, bmp);
  SetBkMode(dc, TRANSPARENT);
  HBRUSH br = CreateSolidBrush(RGB(0xE8, 0x25, 0x3F));
  HPEN pen = CreatePen(PS_NULL, 0, 0);
  HGDIOBJ ob = SelectObject(dc, br); HGDIOBJ op = SelectObject(dc, pen);
  RoundRect(dc, 1, 1, S - 1, S - 1, 9, 9);
  SelectObject(dc, op); SelectObject(dc, ob);
  DeleteObject(pen);
  HBRUSH gloss = CreateSolidBrush(RGB(0xFF, 0x8A, 0x96));
  HPEN pen2 = CreatePen(PS_NULL, 0, 0);
  ob = SelectObject(dc, gloss); op = SelectObject(dc, pen2);
  RoundRect(dc, 3, 2, S - 3, 13, 7, 7);
  SelectObject(dc, op); SelectObject(dc, ob);
  DeleteObject(pen2); DeleteObject(gloss); DeleteObject(br);
  HFONT f = CreateFontW(-21, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Bahnschrift");
  if (!f) f = CreateFontW(-21, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial Black");
  HGDIOBJ of = SelectObject(dc, f);
  SetTextColor(dc, RGB(255, 255, 255));
  RECT tr = {0, 4, S, S - 1};
  DrawTextW(dc, L"B", -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
  SelectObject(dc, of);
  if (f) DeleteObject(f);
  SelectObject(dc, old);
  DeleteDC(dc);
  unsigned int *px = (unsigned int *)bits;
  for (int i = 0; i < S * S; i++) {
    unsigned int v = px[i];
    if (v) px[i] = 0xFF000000u | v;
  }
  ICONINFO ii; memset(&ii, 0, sizeof(ii));
  ii.fIcon = TRUE; ii.hbmColor = bmp;
  HBITMAP mask = CreateBitmap(S, S, 1, 1, NULL);
  if (mask) {
    HDC mdc = CreateCompatibleDC(NULL);
    HGDIOBJ om = SelectObject(mdc, mask);
    for (int yy = 0; yy < S; yy++) for (int xx = 0; xx < S; xx++) SetPixel(mdc, xx, yy, (px[yy * S + xx] & 0xFF000000u) ? RGB(0xFF,0xFF,0xFF) : RGB(0,0,0));
    SelectObject(mdc, om);
    DeleteDC(mdc);
  }
  ii.hbmMask = mask;
  cached = CreateIconIndirect(&ii);
  if (mask) DeleteObject(mask);
  DeleteObject(bmp);
  return cached;
}static HWND bk_tray_hwnd;
static HANDLE bk_tray_thread;
static DWORD bk_tray_tid;
#define BK_TRAY_MSG (WM_USER + 1)
#define BK_TRAY_ID_CONFIG 1001
#define BK_TRAY_ID_RESTART 1002
#define BK_TRAY_ID_EXIT 1003
static LRESULT CALLBACK bk_tray_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  if (msg == BK_TRAY_MSG) {
    if (LOWORD(lParam) == WM_LBUTTONUP || LOWORD(lParam) == WM_LBUTTONDBLCLK) bk_open_config();
    else if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
      HMENU menu = CreatePopupMenu();
      if (menu) {
        AppendMenuW(menu, MF_STRING, BK_TRAY_ID_CONFIG, L"Configuraci\u00F3n");
        AppendMenuW(menu, MF_STRING, BK_TRAY_ID_RESTART, L"Reiniciar");
        AppendMenuW(menu, MF_STRING, BK_TRAY_ID_EXIT, L"Salir");
        POINT pt; GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, NULL);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
        if (cmd == BK_TRAY_ID_CONFIG) bk_open_config();
        else if (cmd == BK_TRAY_ID_RESTART) bk_enqueue(BK_EV_TRAY_RESTART);
        else if (cmd == BK_TRAY_ID_EXIT) bk_enqueue(BK_EV_TRAY_EXIT);
      }
    }
    return 0;
  }
  if (msg == WM_COMMAND) {
    if (LOWORD(wParam) == BK_TRAY_ID_CONFIG) bk_open_config();
    else if (LOWORD(wParam) == BK_TRAY_ID_RESTART) bk_enqueue(BK_EV_TRAY_RESTART);
    else if (LOWORD(wParam) == BK_TRAY_ID_EXIT) bk_enqueue(BK_EV_TRAY_EXIT);
    return 0;
  }
  if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}
static DWORD WINAPI bk_tray_thread_proc(LPVOID arg) {
  (void)arg;
  bk_tray_tid = GetCurrentThreadId();
  WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
  wc.lpfnWndProc = bk_tray_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"BloodKnobTray";
  RegisterClassW(&wc);
  HWND hwnd = CreateWindowExW(0, L"BloodKnobTray", L"BloodKnob", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
  if (!hwnd) return 0;
  bk_tray_hwnd = hwnd;
  HICON icon = NULL;
  HMODULE hm = GetModuleHandleW(NULL);
  if (hm && FindResourceW(hm, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(3))) icon = LoadIconW(hm, MAKEINTRESOURCEW(1));
  if (!icon) icon = bk_app_icon();
  if (!icon) icon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
  NOTIFYICONDATAW nid; memset(&nid, 0, sizeof(nid));
  nid.cbSize = sizeof(nid); nid.hWnd = hwnd; nid.uID = 1; nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP; nid.uCallbackMessage = BK_TRAY_MSG; nid.hIcon = icon;
  lstrcpynW(nid.szTip, L"BloodKnob", (int)(sizeof(nid.szTip)/sizeof(nid.szTip[0])));
  Shell_NotifyIconW(NIM_ADD, &nid);
  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
  Shell_NotifyIconW(NIM_DELETE, &nid);
  if (icon) DestroyIcon(icon);
  bk_tray_hwnd = NULL;
  return 0;
}
void bk_tray_start(void) {
  bk_get_event();
  if (bk_tray_thread) return;
  bk_tray_hwnd = NULL; bk_tray_tid = 0;
  bk_tray_thread = CreateThread(NULL, 0, bk_tray_thread_proc, NULL, 0, NULL);
}
void bk_tray_stop(void) {
  if (!bk_tray_thread) return;
  if (bk_tray_hwnd) PostMessageW(bk_tray_hwnd, WM_QUIT, 0, 0);
  else if (bk_tray_tid) PostThreadMessageW(bk_tray_tid, WM_QUIT, 0, 0);
  WaitForSingleObject(bk_tray_thread, 2000);
  CloseHandle(bk_tray_thread);
  bk_tray_thread = NULL; bk_tray_hwnd = NULL; bk_tray_tid = 0;
}

static unsigned int bk_th_bg = 0xE61C1C22u, bk_th_fg = 0xFFFFFFFFu, bk_th_accent = 0xFF4C8DFFu, bk_th_sel = 0x33FFFFFFu;
void bk_osd_theme(unsigned int bg, unsigned int fg, unsigned int accent, unsigned int sel) { bk_th_bg=bg; bk_th_fg=fg; bk_th_accent=accent; bk_th_sel=sel; }
static int bk_osd_pos = 0;
void bk_osd_position(int pos) { bk_osd_pos = pos; }
static HWND bk_osd_hwnd;
static LRESULT CALLBACK bk_osd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) { (void)hwnd; (void)wParam; (void)lParam; if (msg == WM_DESTROY) return 0; return DefWindowProcW(hwnd, msg, wParam, lParam); }
static HWND bk_osd_ensure(void) {
  if (bk_osd_hwnd && IsWindow(bk_osd_hwnd)) return bk_osd_hwnd;
  WNDCLASSW wc; memset(&wc, 0, sizeof(wc)); wc.lpfnWndProc = bk_osd_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"BloodKnobOsd";
  RegisterClassW(&wc);
  bk_osd_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"BloodKnobOsd", L"BloodKnob", WS_POPUP, 0, 0, 340, 84, NULL, NULL, GetModuleHandleW(NULL), NULL);
  return bk_osd_hwnd;
}
static COLORREF bk_rgb_of(unsigned int argb) { return RGB((argb >> 16) & 0xFFu, (argb >> 8) & 0xFFu, argb & 0xFFu); }
static unsigned int bk_blend_argb_over(unsigned int fg, unsigned int bg, unsigned int fg_alpha) {
  unsigned int a = fg_alpha > 255 ? 255 : fg_alpha;
  unsigned int r = (((fg >> 16)&0xFFu)*a + ((bg>>16)&0xFFu)*(255-a)) / 255;
  unsigned int g = (((fg >> 8)&0xFFu)*a + ((bg>>8)&0xFFu)*(255-a)) / 255;
  unsigned int b = ((fg&0xFFu)*a + (bg&0xFFu)*(255-a)) / 255;
  return 0xFF000000u | (r<<16) | (g<<8) | b;
}
typedef struct { HDC dc; HBITMAP bmp; HBITMAP old; void *bits; int w; int h; } BkSurf;
static int bk_surf_begin(BkSurf *s, int w, int h) {
  memset(s, 0, sizeof(*s)); s->w=w; s->h=h;
  BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
  s->bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &s->bits, NULL, 0);
  if (!s->bmp || !s->bits) return 0;
  memset(s->bits, 0, (size_t)w*(size_t)h*4);
  s->dc = CreateCompatibleDC(NULL); if (!s->dc) return 0;
  s->old = (HBITMAP)SelectObject(s->dc, s->bmp);
  SetBkMode(s->dc, TRANSPARENT);
  return 1;
}
static void bk_surf_fill_rounded(HDC dc, int w, int h, unsigned int argb) {
  HBRUSH br = CreateSolidBrush(bk_rgb_of(argb));
  HPEN pen = CreatePen(PS_NULL, 0, 0);
  HGDIOBJ ob = SelectObject(dc, br); HGDIOBJ op = SelectObject(dc, pen);
  RoundRect(dc, 0, 0, w, h, 28, 28);
  SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen); DeleteObject(br);
  (void)bk_blend_argb_over;
}
static float bk_present_scale = 1.0f;
static int bk_present_yoff = 0;
static void bk_surf_present(BkSurf *s) {
  unsigned int *px = (unsigned int *)s->bits;
  size_t n = (size_t)s->w * (size_t)s->h;
  for (size_t i = 0; i < n; i++) { unsigned int v = px[i]; unsigned int a = v >> 24; if (!a) continue; unsigned int a2 = (unsigned int)((float)a * bk_present_scale); unsigned int r = (((v >> 16) & 0xFFu) * a2) / 255; unsigned int g = (((v >> 8) & 0xFFu) * a2) / 255; unsigned int b = ((v & 0xFFu) * a2) / 255; px[i] = (a2 << 24) | (r << 16) | (g << 8) | b; }
  HWND hwnd = bk_osd_ensure();
  if (hwnd) {
    RECT rc; memset(&rc, 0, sizeof(rc));
    HWND fg = GetForegroundWindow();
    POINT curpt; curpt.x = 0; curpt.y = 0; GetCursorPos(&curpt);
    HMONITOR hm = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(curpt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi; memset(&mi, 0, sizeof(mi)); mi.cbSize = sizeof(mi);
    if (hm && GetMonitorInfoW(hm, &mi)) rc = mi.rcWork;
    else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &rc, 0)) { rc.left = 0; rc.top = 0; rc.right = (LONG)GetSystemMetrics(SM_CXSCREEN); rc.bottom = (LONG)GetSystemMetrics(SM_CYSCREEN); }
    int x = rc.left + ((rc.right - rc.left) - s->w) / 2;
    int y = rc.bottom - s->h - 12;
    if (bk_osd_pos == 1) { x = rc.left + 12; }
    else if (bk_osd_pos == 2) { x = rc.right - s->w - 12; }
    else if (bk_osd_pos == 3) { y = rc.top + 12; }
    POINT dst; dst.x = x; dst.y = y + bk_present_yoff; SIZE sz; sz.cx = s->w; sz.cy = s->h; POINT src; src.x = 0; src.y = 0;
    BLENDFUNCTION bf; bf.BlendOp = AC_SRC_OVER; bf.BlendFlags = 0; bf.SourceConstantAlpha = 255; bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd, NULL, &dst, &sz, s->dc, &src, 0, &bf, ULW_ALPHA);
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, s->w, s->h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }
}
static void bk_surf_end(BkSurf *s) {
  if (s->dc) { if (s->old) SelectObject(s->dc, s->old); DeleteDC(s->dc); }
  if (s->bmp) DeleteObject(s->bmp);
  memset(s, 0, sizeof(*s));
}
static void bk_draw_text(HDC dc, const wchar_t *txt, RECT *rc, unsigned int argb, HFONT font, UINT fmt) {
  HGDIOBJ of = SelectObject(dc, font);
  SetTextColor(dc, bk_rgb_of(argb));
  DrawTextW(dc, txt, -1, rc, fmt);
  SelectObject(dc, of);
}
static float bk_sdf_rr(float x, float y, float cx, float cy, float hx, float hy, float r) {
  float qx = fabsf(x - cx) - (hx - r);
  float qy = fabsf(y - cy) - (hy - r);
  float ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0;
  float inside = qx > qy ? qx : qy;
  if (inside > 0) inside = 0;
  return sqrtf(ax * ax + ay * ay) + inside - r;
}
static void bk_glassify(BkSurf *s) {
  unsigned int bg = bk_th_bg;
  unsigned br0 = (bg >> 16) & 0xFFu, bg0 = (bg >> 8) & 0xFFu, bb0 = bg & 0xFFu;
  int light = (br0 * 299 + bg0 * 587 + bb0 * 114) / 1000 > 140;
  unsigned *px = (unsigned int *)s->bits;
  float cx = s->w * 0.5f, cy = s->h * 0.5f;
  for (int y = 0; y < s->h; y++) {
    float t = s->h > 1 ? (float)y / (float)(s->h - 1) : 0.0f;
    for (int x = 0; x < s->w; x++) {
      float d = bk_sdf_rr((float)x, (float)y, cx, cy, cx - 0.5f, cy - 0.5f, 28.0f);
      if (d > 0.0f) continue;
      unsigned r = br0, g = bg0, b = bb0;
      unsigned ga = (unsigned)((1.0f - t) * (1.0f - t) * (light ? 55.0f : 28.0f));
      r = (r * (255 - ga) + 255 * ga) / 255; g = (g * (255 - ga) + 255 * ga) / 255; b = (b * (255 - ga) + 255 * ga) / 255;
      unsigned sa = (unsigned)(t * t * 40.0f);
      r = (r * (255 - sa)) / 255; g = (g * (255 - sa)) / 255; b = (b * (255 - sa)) / 255;
      if (d > -1.7f) {
        float ea = light ? 70.0f : 55.0f + (1.0f - t) * 95.0f;
        unsigned er = light ? 0 : 255, eg = light ? 0 : 255, eb = light ? 0 : 255;
        unsigned ea_i = (unsigned)ea;
        r = (r * (255 - ea_i) + er * ea_i) / 255; g = (g * (255 - ea_i) + eg * ea_i) / 255; b = (b * (255 - ea_i) + eb * ea_i) / 255;
      }
      unsigned hash = (unsigned)(x * 374761393 + y * 668265263);
      hash = (hash ^ (hash >> 13)) * 1274126177u;
      if ((hash & 0xFFu) < 7u) {
        int dv = (hash & 0x100u) ? 9 : -9;
        int nr = (int)r + dv, ng = (int)g + dv, nb = (int)b + dv;
        r = (unsigned)(nr < 0 ? 0 : nr > 255 ? 255 : nr);
        g = (unsigned)(ng < 0 ? 0 : ng > 255 ? 255 : ng);
        b = (unsigned)(nb < 0 ? 0 : nb > 255 ? 255 : nb);
      }
      px[y * s->w + x] = (222u << 24) | (r << 16) | (g << 8) | b;
    }
  }
}
static void bk_rect_gloss(BkSurf *s, int x0, int y0, int x1, int y1, float rad) {
  unsigned *px = (unsigned int *)s->bits;
  float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f, hx = (x1 - x0) * 0.5f - 0.5f, hy = (y1 - y0) * 0.5f - 0.5f;
  int hgt = y1 - y0;
  for (int y = y0; y < y1; y++) {
    if (y < 0 || y >= s->h) continue;
    float t = hgt > 1 ? (float)(y - y0) / (float)(hgt - 1) : 0.0f;
    for (int x = x0; x < x1; x++) {
      if (x < 0 || x >= s->w) continue;
      float d = bk_sdf_rr((float)x, (float)y, cx, cy, hx, hy, rad);
      if (d > 0.0f) continue;
      unsigned v = px[y * s->w + x];
      unsigned a = (v >> 24) & 0xFFu;
      if (!a && v) a = 255;
      if (!a) continue;
      unsigned r = (v >> 16) & 0xFFu, g = (v >> 8) & 0xFFu, b = v & 0xFFu;
      unsigned ga = (unsigned)((1.0f - t) * (1.0f - t) * 30.0f);
      r = (r * (255 - ga) + 255 * ga) / 255; g = (g * (255 - ga) + 255 * ga) / 255; b = (b * (255 - ga) + 255 * ga) / 255;
      unsigned sa = (unsigned)(t * t * 20.0f);
      r = (r * (255 - sa)) / 255; g = (g * (255 - sa)) / 255; b = (b * (255 - sa)) / 255;
      if (d > -1.6f) {
        unsigned ea = 55;
        r = (r * (255 - ea) + 255 * ea) / 255; g = (g * (255 - ea) + 255 * ea) / 255; b = (b * (255 - ea) + 255 * ea) / 255;
      }
      px[y * s->w + x] = (a << 24) | (r << 16) | (g << 8) | b;
    }
  }
}
static void bk_fill_rr(HDC dc, int x0, int y0, int x1, int y1, int rad, unsigned int argb) {
  HBRUSH br = CreateSolidBrush(bk_rgb_of(argb));
  HPEN pen = CreatePen(PS_NULL, 0, 0);
  HGDIOBJ ob = SelectObject(dc, br); HGDIOBJ op = SelectObject(dc, pen);
  RoundRect(dc, x0, y0, x1, y1, rad * 2, rad * 2);
  SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen); DeleteObject(br);
}
static HFONT bk_font_face(const wchar_t *face, int size, int weight) {
  return CreateFontW(size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}
static void bk_text_spaced(HDC dc, const wchar_t *txt, int x, int y, unsigned int argb, HFONT font, int spacing) {
  HGDIOBJ of = SelectObject(dc, font);
  SetTextColor(dc, bk_rgb_of(argb));
  int n = lstrlenW(txt);
  if (n > 48) n = 48;
  INT dx[48];
  for (int i = 0; i < n; i++) {
    wchar_t ch[2]; ch[0] = txt[i]; ch[1] = 0;
    SIZE sz; sz.cx = 8; sz.cy = 0;
    GetTextExtentPoint32W(dc, ch, 1, &sz);
    dx[i] = sz.cx + spacing;
  }
  ExtTextOutW(dc, x, y, 0, NULL, txt, n, dx);
  SelectObject(dc, of);
}
static void bk_initials(const wchar_t *name, wchar_t *out) {
  out[0] = 0; out[1] = 0;
  int j = 0;
  for (int i = 0; name[i] && j < 2; i++) {
    wchar_t c = name[i];
    if (c == L' ') continue;
    if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
    out[j++] = c;
    if (j == 1) { const wchar_t *sp = wcschr(name, L' '); if (sp && sp[1]) { wchar_t c2 = sp[1]; if (c2 >= L'a' && c2 <= L'z') c2 = (wchar_t)(c2 - L'a' + L'A'); out[j++] = c2; } }
  }
  if (!out[0]) out[0] = L'?';
}
static float bk_ease_out(float t) { float u = 1.0f - t; return 1.0f - u * u * u; }
static unsigned char bk_wav[16384];
static void bk_tone(float f0, float f1, int ms, int vol) {
  const int rate = 22050;
  int n = rate * ms / 1000;
  if (n > 7000) n = 7000;
  unsigned char *h = bk_wav;
  unsigned int data_bytes = (unsigned int)(n * 2);
  memcpy(h, "RIFF", 4); unsigned int v = 36 + data_bytes; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVE", 4);
  memcpy(h + 12, "fmt ", 4); unsigned int ssz = 16; memcpy(h + 16, &ssz, 4);
  unsigned short fmt = 1, ch = 1; unsigned int sr = (unsigned int)rate, brate = (unsigned int)(rate * 2);
  unsigned short ba = 2, bits = 16;
  memcpy(h + 20, &fmt, 2); memcpy(h + 22, &ch, 2); memcpy(h + 24, &sr, 4); memcpy(h + 28, &brate, 4); memcpy(h + 32, &ba, 2); memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4); memcpy(h + 40, &data_bytes, 4);
  short *samples = (short *)(h + 44);
  float phase = 0.0f;
  const float two_pi = 6.283185307179586f;
  for (int i = 0; i < n; i++) {
    float t = n > 1 ? (float)i / (float)(n - 1) : 0.0f;
    float freq = f0 + (f1 - f0) * t;
    phase += two_pi * freq / (float)rate;
    float env = (float)vol / 100.0f;
    float attack = t < 0.08f ? t / 0.08f : 1.0f;
    float decay = 1.0f - 0.72f * t;
    float s = sinf(phase) * env * attack * decay;
    long sv = (long)(s * 32767.0f);
    if (sv > 32767) sv = 32767; if (sv < -32768) sv = -32768;
    samples[i] = (short)sv;
  }
  PlaySoundA((LPCSTR)bk_wav, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
void bk_ui_sound(int kind) {
  switch (kind) {
    case 0: bk_tone(1900.0f, 1500.0f, 35, 16); break;
    case 1: bk_tone(520.0f, 880.0f, 120, 26); break;
    case 2: bk_tone(880.0f, 1320.0f, 90, 24); break;
    case 3: bk_tone(720.0f, 420.0f, 90, 22); break;
    case 4: bk_tone(300.0f, 140.0f, 110, 30); break;
    case 5: bk_tone(420.0f, 760.0f, 100, 26); break;
    case 6: bk_tone(2400.0f, 2000.0f, 22, 9); break;
    default: break;
  }
}
static void bk_pset(BkSurf *s, int x, int y, unsigned int argb) {
  if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
  ((unsigned int *)s->bits)[y * s->w + x] = argb;
}static HICON bk_icon_for_idx(int idx, int is_master) {
  if (is_master || idx < 0 || idx >= bk_sess_count) return NULL;
  BkSess *s = &bk_sess[idx];
  if (s->icon) return s->icon;
  if (!s->path[0]) return NULL;
  UINT n = ExtractIconExW(s->path, 0, &s->icon, NULL, 1);
  if (n == 0) s->icon = NULL;
  return s->icon;
}static void bk_draw_tile(BkSurf *s, int x, int y, int sz, const wchar_t *name, int selected, HICON icon) {
  wchar_t ini[3]; bk_initials(name, ini);
  unsigned int tile = bk_blend_argb_over(selected ? 0xFFFFFFFFu : 0xFF8A8A92u, bk_th_bg, selected ? 64u : 42u);
  bk_fill_rr(s->dc, x, y, x + sz, y + sz, 9, tile);
  bk_rect_gloss(s, x, y, x + sz, y + sz, 9.0f);
  if (icon) { DrawIconEx(s->dc, x + 3, y + 3, icon, sz - 6, sz - 6, 0, NULL, DI_NORMAL); return; }
  HFONT f = bk_font_face(L"Bahnschrift", -11, FW_SEMIBOLD);
  RECT rc = {x, y - 1, x + sz, y + sz};
  bk_draw_text(s->dc, ini, &rc, selected ? 0xFFFFFFFFu : bk_blend_argb_over(bk_th_fg, bk_th_bg, 200u), f, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
  if (f) DeleteObject(f);
}
static void bk_draw_menu(int selected, int pill_top) {
  bk_osd_ensure();
  int total = bk_total_count();
  int rows = total > 0 ? total : 1;
  int w = 360;
  int top_pad = 10, title_h = 30, row_h = 42, bot_pad = 14;
  int h = top_pad + title_h + rows * row_h + bot_pad;
  BkSurf s; if (!bk_surf_begin(&s, w, h)) return;
  bk_surf_fill_rounded(s.dc, w, h, bk_th_bg);
  bk_glassify(&s);
  int sel = total > 0 ? selected : 0;
  if (sel < 0) sel = 0; if (total > 0 && sel >= total) sel = total - 1;
  bk_fill_rr(s.dc, 14, top_pad + 2, 14 + 22, top_pad + 24, 6, bk_th_accent);
  bk_rect_gloss(&s, 14, top_pad + 2, 36, top_pad + 24, 6.0f);
  HFONT f_logo = bk_font_face(L"Bahnschrift", -14, FW_BOLD);
  RECT lr = {14, top_pad + 1, 36, top_pad + 25};
  bk_draw_text(s.dc, L"B", &lr, 0xFFFFFFFFu, f_logo, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
  if (f_logo) DeleteObject(f_logo);
  HFONT f_word = bk_font_face(L"Bahnschrift", -15, FW_SEMIBOLD);
  bk_text_spaced(s.dc, L"BLOODKNOB", 44, top_pad + 6, bk_th_fg, f_word, 3);
  if (f_word) DeleteObject(f_word);
  wchar_t cbuf[32];
  if (total > 0) wsprintfW(cbuf, L"%d APPS", total); else lstrcpyW(cbuf, L"0 APPS");
  HFONT f_mono = bk_font_face(L"Consolas", -11, FW_NORMAL);
  RECT cr = {w - 110, top_pad, w - 14, top_pad + title_h};
  bk_draw_text(s.dc, cbuf, &cr, bk_blend_argb_over(bk_th_fg, bk_th_bg, 150u), f_mono, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
  HFONT f_row = bk_font_face(L"Segoe UI Variable Text", -15, FW_NORMAL);
  HFONT f_rowb = bk_font_face(L"Segoe UI Variable Text", -15, FW_SEMIBOLD);
  HFONT f_pct = bk_font_face(L"Consolas", -13, FW_NORMAL);
  HFONT f_pctb = bk_font_face(L"Consolas", -13, FW_BOLD);
  {
    unsigned int hl = bk_blend_argb_over(bk_th_fg, bk_th_bg, 36u) | 0xFF000000u;
    unsigned int hl2 = bk_blend_argb_over(bk_th_fg, bk_th_bg, 52u) | 0xFF000000u;
    int hy = top_pad + title_h - 1;
    for (int hx = 18; hx < w - 18; hx++) bk_pset(&s, hx, hy, hl2);
    for (int ri = 0; ri + 1 < rows; ri++) {
      int ry = top_pad + title_h + (ri + 1) * row_h;
      for (int hx = 18; hx < w - 18; hx++) bk_pset(&s, hx, ry, hl);
    }
  }
  int pill_y = pill_top >= 0 ? pill_top : (top_pad + title_h + sel * row_h + 2);
  if (total > 0) {
    unsigned int halo = bk_blend_argb_over(bk_th_accent, bk_th_bg, 64u);
    bk_fill_rr(s.dc, 5, pill_y - 3, w - 5, pill_y + 41, 23, halo);
    bk_fill_rr(s.dc, 8, pill_y, w - 8, pill_y + 38, 20, bk_th_accent);
    bk_rect_gloss(&s, 5, pill_y - 3, w - 5, pill_y + 41, 23.0f);
  }
  for (int i = 0; i < rows; i++) {
    int y = top_pad + title_h + i * row_h;
    int is_sel = total > 0 && i == sel;
    const wchar_t *name = L"Sin sesiones de audio";
    wchar_t nbuf[256];
    int muted = 0, vol = -1; HICON tile_icon = NULL;
    if (total > 0) {
      int m, a;
      if (bk_resolve(i, &m, &a)) { name = m ? L"Master" : (nbuf[0] = 0, wcsncpy_s(nbuf, 256, bk_sess[a].name, _TRUNCATE), bk_capitalize(nbuf), nbuf); }
      { int mm, aa; if (bk_resolve(i, &mm, &aa)) tile_icon = bk_icon_for_idx(aa, mm); }
      muted = bk_audio_mute(i) == 1;
      vol = bk_audio_volume(i);
    }
    bk_draw_tile(&s, 18, y + 7, 28, name, is_sel, tile_icon);
    unsigned int name_col = bk_th_fg;
    if (muted && !is_sel) name_col = bk_blend_argb_over(bk_th_fg, bk_th_bg, 140u);
    RECT nr = {56, y, w - 108, y + row_h};
    bk_draw_text(s.dc, name, &nr, name_col, is_sel ? f_rowb : f_row, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    wchar_t vbuf[16];
    unsigned int pct_col;
    if (total == 0) { vbuf[0] = 0; pct_col = bk_th_fg; }
    else if (muted) { lstrcpyW(vbuf, L"MUTE"); pct_col = is_sel ? 0xFFFFFFFFu : bk_th_accent; }
    else { if (vol < 0) lstrcpyW(vbuf, L"--"); else wsprintfW(vbuf, L"%d%%", vol / 10); pct_col = is_sel ? 0xFFFFFFFFu : bk_blend_argb_over(bk_th_fg, bk_th_bg, 190u); }
    if (vbuf[0]) { RECT vr = {w - 108, y, w - 16, y + row_h}; bk_draw_text(s.dc, vbuf, &vr, pct_col, is_sel ? f_pctb : f_pct, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX); }
  }
  if (f_mono) DeleteObject(f_mono);
  if (f_row) DeleteObject(f_row); if (f_rowb) DeleteObject(f_rowb);
  if (f_pct) DeleteObject(f_pct); if (f_pctb) DeleteObject(f_pctb);
  bk_surf_present(&s);
  bk_surf_end(&s);
}
static void bk_draw_volume(const char *titleUtf8, int permille, int muted) {
  bk_osd_ensure();
  int w = 360, h = 100;
  wchar_t title[256]; title[0] = 0;
  if (titleUtf8 && titleUtf8[0]) { int need = MultiByteToWideChar(CP_UTF8, 0, titleUtf8, -1, NULL, 0); if (need > 1) MultiByteToWideChar(CP_UTF8, 0, titleUtf8, -1, title, need < 256 ? need : 256); }
  if (!title[0]) lstrcpyW(title, L"BloodKnob");
  int vol = bk_clamp_in(permille);
  BkSurf s; if (!bk_surf_begin(&s, w, h)) return;
  bk_surf_fill_rounded(s.dc, w, h, bk_th_bg);
  bk_glassify(&s);
  bk_draw_tile(&s, 16, 14, 32, title, 0, NULL);
  HFONT f_title = bk_font_face(L"Segoe UI Variable Text", -16, FW_SEMIBOLD);
  HFONT f_pct = bk_font_face(L"Consolas", -19, FW_BOLD);
  HFONT f_cap = bk_font_face(L"Consolas", -10, FW_NORMAL);
  RECT tr = {58, 10, w - 118, 36};
  bk_draw_text(s.dc, title, &tr, bk_th_fg, f_title, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
  { RECT capr = {59, 38, w - 16, 54}; bk_draw_text(s.dc, muted ? L"S I L E N C I A D O" : L"V O L U M E N", &capr, bk_blend_argb_over(bk_th_fg, bk_th_bg, muted ? 210u : 140u), f_cap, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX); }
  wchar_t vbuf[32];
  if (muted) lstrcpyW(vbuf, L"MUTE"); else wsprintfW(vbuf, L"%d%%", vol / 10);
  RECT vr = {w - 118, 10, w - 16, 54};
  bk_draw_text(s.dc, vbuf, &vr, muted ? bk_th_accent : bk_th_fg, f_pct, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
  int bx = 16, by = 66, bw = w - 32, bh = 12;
  unsigned int bgbar = bk_blend_argb_over(bk_th_fg, bk_th_bg, 46);
  bk_fill_rr(s.dc, bx, by, bx + bw, by + bh, 6, bgbar);
  int fillw = (bw * vol) / 1000;
  if (!muted && fillw >= 8) {
    bk_fill_rr(s.dc, bx, by, bx + fillw, by + bh, 6, bk_th_accent);
    bk_rect_gloss(&s, bx, by, bx + fillw, by + bh, 6.0f);
    int cx = bx + fillw - 2, cy = by + bh / 2;
    unsigned int *px = (unsigned int *)s.bits;
    for (int yy = cy - 7; yy <= cy + 7; yy++) {
      if (yy < 0 || yy >= s.h) continue;
      for (int xx = cx - 7; xx <= cx + 7; xx++) {
        if (xx < 0 || xx >= s.w) continue;
        int dx = xx - cx, dy = yy - cy;
        if (dx * dx + dy * dy > 49) continue;
        unsigned v = px[yy * s.w + xx];
        unsigned r = (v >> 16) & 0xFFu, g = (v >> 8) & 0xFFu, b = v & 0xFFu;
        unsigned ga = (unsigned)(70 * (49 - (dx * dx + dy * dy)) / 49);
        r = (r * (255 - ga) + 255 * ga) / 255; g = (g * (255 - ga) + 255 * ga) / 255; b = (b * (255 - ga) + 255 * ga) / 255;
        px[yy * s.w + xx] = (0xFFu << 24) | (r << 16) | (g << 8) | b;
      }
    }
  }
  if (f_title) DeleteObject(f_title); if (f_pct) DeleteObject(f_pct); if (f_cap) DeleteObject(f_cap);
  bk_surf_present(&s);
  bk_surf_end(&s);
}
static int bk_menu_open = 0;
static int bk_last_sel = -1;
static float bk_pill_float = -1.0f;
void bk_osd_menu(int selected) {
  bk_osd_ensure();
  int total = bk_total_count();
  int sel = total > 0 ? selected : 0;
  if (sel < 0) sel = 0; if (total > 0 && sel >= total) sel = total - 1;
  int target = 10 + 30 + sel * 42 + 2;
  if (!bk_menu_open) {
    for (int i = 0; i < 10; i++) {
      float t = (float)(i + 1) / 10.0f;
      float e = bk_ease_out(t);
      bk_present_scale = e;
      bk_present_yoff = (int)((1.0f - e) * 14.0f + 0.5f);
      bk_draw_menu(sel, (int)((float)target - 12.0f * (1.0f - e) + 0.5f));
      Sleep(16);
    }
    bk_present_scale = 1.0f; bk_present_yoff = 0;
    bk_menu_open = 1; bk_pill_float = (float)target;
  } else if (sel != bk_last_sel && bk_pill_float >= 0.0f) {
    bk_ui_sound(0);
    float from = bk_pill_float;
    for (int i = 0; i < 8; i++) {
      float t = (float)(i + 1) / 8.0f;
      float e = bk_ease_out(t);
      bk_draw_menu(sel, (int)(from + ((float)target - from) * e + 0.5f));
      Sleep(14);
    }
    bk_pill_float = (float)target;
  } else {
    bk_draw_menu(sel, target);
    bk_pill_float = (float)target;
  }
  bk_last_sel = sel;
}
static int bk_disp_vol = -1;
static int bk_disp_muted = 0;
static wchar_t bk_disp_title[256];
void bk_osd_volume(const char *titleUtf8, int permille, int muted) {
  int vol = bk_clamp_in(permille);
  wchar_t title[256]; title[0] = 0;
  if (titleUtf8 && titleUtf8[0]) { int need = MultiByteToWideChar(CP_UTF8, 0, titleUtf8, -1, NULL, 0); if (need > 1) MultiByteToWideChar(CP_UTF8, 0, titleUtf8, -1, title, need < 256 ? need : 256); }
  if (!title[0]) lstrcpyW(title, L"BloodKnob");
  int same = bk_disp_vol >= 0 && muted == bk_disp_muted && wcscmp(title, bk_disp_title) == 0;
  if (same && vol != bk_disp_vol) {
    bk_ui_sound(6);
    int from = bk_disp_vol;
    for (int i = 0; i < 6; i++) {
      float t = (float)(i + 1) / 6.0f;
      float e = bk_ease_out(t);
      int dv = from + (int)(((float)(vol - from) * e) + (vol >= from ? 0.5f : -0.5f));
      bk_draw_volume(titleUtf8, dv, muted);
      Sleep(12);
    }
  } else {
    bk_draw_volume(titleUtf8, vol, muted);
  }
  bk_disp_vol = vol; bk_disp_muted = muted;
  lstrcpyW(bk_disp_title, title);
}void bk_osd_hide(void) { bk_menu_open = 0; bk_last_sel = -1; bk_pill_float = -1.0f; bk_disp_vol = -1; bk_present_scale = 1.0f; bk_present_yoff = 0; if (bk_osd_hwnd && IsWindow(bk_osd_hwnd)) ShowWindow(bk_osd_hwnd, SW_HIDE); }


