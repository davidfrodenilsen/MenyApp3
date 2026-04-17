#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <gdiplus.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <iostream>
#include <memory>
#include <map>
#include <algorithm>
#include <cfloat>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <fcntl.h>
#include <io.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>

#pragma comment (lib,"Gdiplus.lib")
#pragma comment (lib, "User32.lib")
#pragma comment (lib, "Gdi32.lib")
#pragma comment (lib, "Shell32.lib")
#pragma comment (lib, "Ole32.lib")
#pragma comment (lib, "Shlwapi.lib")
#pragma comment (lib, "d2d1.lib")
#pragma comment (lib, "dwrite.lib")
#pragma comment (lib, "winmm.lib")

using namespace Gdiplus;

// --- TinyJson: Minimal Parser + Serializer ---
namespace TinyJson {
    struct Value {
        virtual ~Value() = default;
        virtual std::string as_string() { return ""; }
        virtual double as_number() { return 0.0; }
        virtual bool as_bool() { return false; }
        virtual bool is_array() { return false; }
        virtual bool is_object() { return false; }
        virtual std::string stringify(int indent = 0) = 0;
        virtual Value* get(const std::string& key) { return nullptr; }
        virtual Value* get(size_t index) { return nullptr; }
        virtual size_t size() { return 0; }
    };

    struct String : Value {
        std::string v;
        String(std::string s) : v(s) {}
        std::string as_string() override { return v; }
        std::string stringify(int indent) override {
            std::string res = "\"";
            for (char c : v) {
                if (c == '\\') res += "\\\\";
                else if (c == '"') res += "\\\"";
                else res += c;
            }
            res += "\"";
            return res;
        }
    };

    struct Number : Value {
        double v;
        Number(double d) : v(d) {}
        double as_number() override { return v; }
        std::string stringify(int indent) override {
            char buf[64];
            if (v == (int)v) sprintf(buf, "%d", (int)v);
            else sprintf(buf, "%.2f", v);
            return std::string(buf);
        }
    };

    struct Bool : Value {
        bool v;
        Bool(bool b) : v(b) {}
        bool as_bool() override { return v; }
        std::string stringify(int indent) override { return v ? "true" : "false"; }
    };

    struct Object : Value {
        std::map<std::string, std::shared_ptr<Value>> fields;
        bool is_object() override { return true; }
        Value* get(const std::string& key) override {
            if (fields.count(key)) return fields[key].get();
            return nullptr;
        }
        std::string stringify(int indent) override {
            std::string res = "{\n";
            std::string pad(indent + 2, ' ');
            size_t count = 0;
            for (auto const& pair : fields) {
                res += pad + "\"" + pair.first + "\": " + pair.second->stringify(indent + 2);
                if (++count < fields.size()) res += ",";
                res += "\n";
            }
            res += std::string(indent, ' ') + "}";
            return res;
        }
    };

    struct Array : Value {
        std::vector<std::shared_ptr<Value>> elements;
        bool is_array() override { return true; }
        Value* get(size_t index) override {
            if (index < elements.size()) return elements[index].get();
            return nullptr;
        }
        size_t size() override { return elements.size(); }
        std::string stringify(int indent) override {
            std::string res = "[\n";
            std::string pad(indent + 2, ' ');
            for (size_t i = 0; i < elements.size(); i++) {
                res += pad + elements[i]->stringify(indent + 2);
                if (i < elements.size() - 1) res += ",";
                res += "\n";
            }
            res += std::string(indent, ' ') + "]";
            return res;
        }
    };

    class Parser {
        const std::string& str;
        size_t pos = 0;
        void skip_whitespace() { while (pos < str.length() && isspace(str[pos])) pos++; }
        std::string parse_string() {
            std::string res; pos++; 
            while (pos < str.length() && str[pos] != '"') {
                if (str[pos] == '\\') pos++; res += str[pos++];
            }
            pos++; return res;
        }
        double parse_number() {
            size_t start = pos;
            while (pos < str.length() && (isdigit(str[pos]) || str[pos] == '.' || str[pos] == '-')) pos++;
            return std::stod(str.substr(start, pos - start));
        }
        bool parse_bool() {
            if (str.substr(pos, 4) == "true") { pos += 4; return true; }
            if (str.substr(pos, 5) == "false") { pos += 5; return false; }
            return false;
        }
    public:
        Parser(const std::string& s) : str(s) {}
        std::shared_ptr<Value> parse() {
            skip_whitespace(); if (pos >= str.length()) return nullptr;
            char c = str[pos];
            if (c == '{') {
                auto obj = std::make_shared<Object>(); pos++;
                while (true) {
                    skip_whitespace(); if (str[pos] == '}') { pos++; break; }
                    std::string key = parse_string(); skip_whitespace(); pos++; 
                    obj->fields[key] = parse(); skip_whitespace(); if (str[pos] == ',') pos++;
                }
                return obj;
            } else if (c == '[') {
                auto arr = std::make_shared<Array>(); pos++;
                while (true) {
                    skip_whitespace(); if (str[pos] == ']') { pos++; break; }
                    arr->elements.push_back(parse()); skip_whitespace(); if (str[pos] == ',') pos++;
                }
                return arr;
            } else if (c == '"') return std::make_shared<String>(parse_string());
            else if (isdigit(c) || c == '-') return std::make_shared<Number>(parse_number());
            else if (c == 't' || c == 'f') return std::make_shared<Bool>(parse_bool());
            pos++; return nullptr;
        }
    };
}
// ------------------------------

// --- Domain Models ---
struct IconAnimCache {
    std::vector<Bitmap*> frames; 
    std::mutex mtx;
};

struct Icon {
    float x, y;
    std::wstring path;
    std::wstring description;
    std::wstring image_path;
    std::wstring openCommand;  // Custom command/executable to open this item with
    int size;
    bool closeOnLaunch;
    bool showTerminal;
    Image* sourceImage = nullptr;
    Bitmap* cachedBitmap = nullptr;
    ID2D1Bitmap* d2dBitmap = nullptr;  // GPU-cached bitmap for Direct2D rendering
    std::atomic<int> loadState{0};     // 0=not loaded, 1=loading, 2=loaded

    // Shared Ptr Cache (Keeping structural compatibility if needed)
    std::shared_ptr<IconAnimCache> animCache;

    // Physics state (spring-mass-damper in "water")
    float physDisp = 0.0f;     // Oscillation displacement (maps to scale offset)
    float physVel = 0.0f;      // Oscillation velocity
    float gravOffX = 0.0f;     // Smoothed gravity offset X
    float gravOffY = 0.0f;     // Smoothed gravity offset Y

    // Wave delay ring buffer: stores recent displacement history for propagation delay
    static const int WAVE_HIST_SIZE = 64; // ~1 second at 60fps
    float waveHist[WAVE_HIST_SIZE] = {};
    int waveHistIdx = 0;

    Icon() : animCache(std::make_shared<IconAnimCache>()), x(0), y(0), size(64), closeOnLaunch(false), showTerminal(false) {}
    Icon(const Icon& o) : x(o.x), y(o.y), path(o.path), description(o.description),
        image_path(o.image_path), openCommand(o.openCommand), size(o.size),
        closeOnLaunch(o.closeOnLaunch), showTerminal(o.showTerminal),
        sourceImage(o.sourceImage), cachedBitmap(o.cachedBitmap), d2dBitmap(o.d2dBitmap),
        animCache(o.animCache), physDisp(o.physDisp), physVel(o.physVel),
        gravOffX(o.gravOffX), gravOffY(o.gravOffY), waveHistIdx(o.waveHistIdx) {
        loadState.store(o.loadState.load());
        memcpy(waveHist, o.waveHist, sizeof(waveHist));
    }
    Icon& operator=(const Icon& o) {
        if (this != &o) {
            x=o.x; y=o.y; path=o.path; description=o.description; image_path=o.image_path;
            openCommand=o.openCommand; size=o.size; closeOnLaunch=o.closeOnLaunch;
            showTerminal=o.showTerminal; sourceImage=o.sourceImage; cachedBitmap=o.cachedBitmap;
            d2dBitmap=o.d2dBitmap; animCache=o.animCache; physDisp=o.physDisp; physVel=o.physVel;
            gravOffX=o.gravOffX; gravOffY=o.gravOffY; waveHistIdx=o.waveHistIdx;
            loadState.store(o.loadState.load());
            memcpy(waveHist, o.waveHist, sizeof(waveHist));
        }
        return *this;
    }
};

struct GridCell {
    float x, y, width, height;
    std::wstring description;
};

struct Tab {
    std::wstring name;
    std::vector<Icon> icons;
    std::vector<GridCell> gridCells;
};

// --- Globals ---
std::vector<Tab> g_tabs;
int g_currentTabIndex = 0;
std::wstring g_configPath = L"menyapp_config.json";
std::wstring g_iconFolder = L"Ikoner";
std::wstring g_pythonPath = L"";
HWND g_mainHwnd = NULL;

struct PyErrorInfo {
    std::wstring output;
    std::wstring version;
    std::wstring script;
    std::wstring pyExe;
    std::vector<std::wstring> missingPackages;
    bool hasRequirementsTxt = false; // install with -r requirements.txt
};

// Persistent Window Settings
float g_winX = 100, g_winY = 100, g_winW = 1000, g_winH = 700;
// Persistent Dialog Settings
float g_dlgX = 150, g_dlgY = 150, g_dlgW = 400, g_dlgH = 350; 
HBRUSH g_hbrBackground = NULL;

// Physics engine
bool g_physicsTimerActive = false;

float g_clickX = 0, g_clickY = 0; // For Drag Threshold

// Mouse tracking for gravity effect
float g_mouseX = -1000.0f, g_mouseY = -1000.0f;
bool g_mouseInClient = false;

// Physics constants
const float PHYS_SPRING = 20.0f;       // Spring constant (~1.5 Hz, heavier feel)
const float PHYS_DAMPING = 1.0f;       // Damping (natural decay over ~4-5s)
const float PHYS_CLICK_IMPULSE = -1.5f; // Downward push on click (shrink first)
const float PHYS_KEY_IMPULSE = -0.5f;   // Gentler push for keyboard nav
const float PHYS_WAVE_COUPLING = 2.5f; // Wave propagation to neighbors (reduced to prevent resonance)
const float PHYS_WAVE_DECAY = 100.0f;   // Wave range decay distance (px)
const float PHYS_WAVE_SPEED = 300.0f;   // Wave propagation speed (px/s)
const float PHYS_FIXED_DT = 0.004f;    // Fixed physics sub-step (4ms) for stability
const float PHYS_MAX_DT = 0.05f;       // Max frame time to prevent spiral of death
const float PHYS_GRAV_SMOOTH = 30.0f;  // Gravity smoothing speed (higher = snappier with real dt)

// High-precision timing
LARGE_INTEGER g_perfFreq;
LARGE_INTEGER g_lastPhysTick;
float g_cachedMaxGravPx = 0.0f;
float g_cachedDpi = 96.0f;

// Draw Mode
bool g_isDrawing = false;
float g_drawStartX = 0, g_drawStartY = 0;
float g_drawCurrX = 0, g_drawCurrY = 0;
bool g_windowShown = false;
bool g_windowOpaque = false;
bool g_isShuttingDown = false;
int g_initialShowCmd = SW_SHOWNORMAL;
std::atomic<unsigned int> g_iconLoadGeneration{0};
std::atomic<int> g_activeIconLoads{0};
std::mutex g_iconLoadWaitMutex;
std::condition_variable g_iconLoadWaitCv;
bool g_highResTimerRequested = false;

// --- Direct2D globals ---
ID2D1Factory* g_d2dFactory = nullptr;
ID2D1HwndRenderTarget* g_renderTarget = nullptr;
IDWriteFactory* g_dwriteFactory = nullptr;
ID2D1SolidColorBrush* g_d2dBrush = nullptr;       // Reusable brush (change color per draw)
IDWriteTextFormat* g_fmtTitle = nullptr;           // 12pt bold
IDWriteTextFormat* g_fmtTab = nullptr;             // 10pt center/center
IDWriteTextFormat* g_fmtReg = nullptr;             // 9pt center/top
IDWriteTextFormat* g_fmtItalic = nullptr;          // 10pt italic left/top
ID2D1StrokeStyle* g_dashStroke = nullptr;          // Dashed line for grid cells

// --- Declarations ---
void SaveConfig();
void LoadImageForIcon(Icon& icon);
std::vector<std::wstring> FindPythonInstallations();
std::vector<std::wstring> ExtractMissingPackages(const std::string& rawOutput);
std::vector<std::wstring> ParseRequirementsTxt(const std::wstring& dir);
std::wstring ReadUtf8TextFile(const std::wstring& path);
bool WriteUtf8TextFile(const std::wstring& path, const std::string& content);
void EnableHighResolutionTimer();
void DisableHighResolutionTimer();
void WaitForIconLoadsToFinish();
void ValidateWindowPlacement();
void ShowMainWindowWhenReady(HWND hwnd);
#define WM_PYTHON_ERROR (WM_APP + 2)
#define ID_KEYBOARD_PULSE_TIMER 2
#define WM_ICONS_LOADED (WM_USER + 2)

// Load icons for a single tab on demand so cold startup only pays for the visible tab.
void LoadTabIconsAsync(HWND hwnd, size_t tabIndex) {
    const unsigned int generation = g_iconLoadGeneration.load();
    g_activeIconLoads.fetch_add(1);
    std::thread([hwnd, tabIndex, generation]() {
        // GDI+ needs its own init on this thread
        GdiplusStartupInput gsi; ULONG_PTR token; GdiplusStartup(&token, &gsi, NULL);
        if (tabIndex < g_tabs.size()) {
            for (auto& icon : g_tabs[tabIndex].icons) {
                if (g_isShuttingDown || generation != g_iconLoadGeneration.load()) break;
                int expected = 0;
                if (!icon.loadState.compare_exchange_strong(expected, 1)) continue;

                LoadImageForIcon(icon);
                // Free sourceImage after caching - no longer needed
                if (icon.cachedBitmap && icon.sourceImage) {
                    delete icon.sourceImage;
                    icon.sourceImage = nullptr;
                }
                icon.loadState.store(2);
            }
        }
        GdiplusShutdown(token);
        if (!g_isShuttingDown && generation == g_iconLoadGeneration.load() && IsWindow(hwnd)) {
            PostMessage(hwnd, WM_ICONS_LOADED, 0, 0);
        }
        if (g_activeIconLoads.fetch_sub(1) == 1) {
            std::lock_guard<std::mutex> lock(g_iconLoadWaitMutex);
            g_iconLoadWaitCv.notify_all();
        }
    }).detach();
}
void StartPhysicsTimer(HWND hwnd) {
    if (!g_physicsTimerActive) {
        QueryPerformanceCounter(&g_lastPhysTick);
        EnableHighResolutionTimer();
        SetTimer(hwnd, ID_KEYBOARD_PULSE_TIMER, 8, NULL);  // 8ms for smoother animation
        g_physicsTimerActive = true;
    }
}
std::wstring stringToWstring(const std::string& str);
std::string wstringToString(const std::wstring& wstr);
std::wstring GetExePath();

bool HitTestFrame(const GridCell& cell, float mx, float my, float tolerance = 7.5f) {
    if (mx >= cell.x && mx <= cell.x + cell.width && my >= cell.y && my <= cell.y + cell.height) {
        if (mx > cell.x + tolerance && mx < cell.x + cell.width - tolerance &&
            my > cell.y + tolerance && my < cell.y + cell.height - tolerance) {
            return false; 
        }
        return true; 
    }
    return false;
}

// Background Caching Logic (Keeping it compilable even if unused by Matrix Transform)
void BackgroundCacheLogic() {
    // With Matrix Transform we might not use this anymore, but kept for safety/fallback?
    // User wants ZOOM function (Graphics::ScaleTransform). That renders the *base* icon.
    // So this cache is likely redundant now. Just keep empty to avoid thread errors or remove completely.
    // Removing actual work to save resources since we use Matrix.
}

// --- Helper Classes ---

// Subclass procedure for edit controls to handle Enter/Esc
WNDPROC g_OriginalEditProc = NULL;
LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            HWND parent = GetParent(hwnd);
            SendMessage(parent, WM_COMMAND, IDOK, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            HWND parent = GetParent(hwnd);
            SendMessage(parent, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
    }
    return CallWindowProc(g_OriginalEditProc, hwnd, uMsg, wParam, lParam);
}

class EditIconDialog {
    static HWND hName, hPath, hImagePath, hOpenCmd, hSize;
    static HWND hCloseCheck, hTermCheck;
    static Icon* pIcon;
    static HWND hParentApp;
public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE: 
        {
            CreateWindowW(L"STATIC", L"Name:", WS_CHILD | WS_VISIBLE, 10, 10, 80, 20, hwnd, NULL, NULL, NULL);
            hName = CreateWindowW(L"EDIT", pIcon ? pIcon->description.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 10, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"STATIC", L"Path:", WS_CHILD | WS_VISIBLE, 10, 40, 80, 20, hwnd, NULL, NULL, NULL);
            hPath = CreateWindowW(L"EDIT", pIcon ? pIcon->path.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 40, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"STATIC", L"Image:", WS_CHILD | WS_VISIBLE, 10, 70, 85, 20, hwnd, NULL, NULL, NULL);
            hImagePath = CreateWindowW(L"EDIT", pIcon ? pIcon->image_path.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 70, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"STATIC", L"Open Cmd:", WS_CHILD | WS_VISIBLE, 10, 100, 85, 20, hwnd, NULL, NULL, NULL);
            hOpenCmd = CreateWindowW(L"EDIT", pIcon ? pIcon->openCommand.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 100, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"STATIC", L"Size:", WS_CHILD | WS_VISIBLE, 10, 130, 80, 20, hwnd, NULL, NULL, NULL);
            wchar_t szBuf[10]; wsprintfW(szBuf, L"%d", pIcon ? pIcon->size : 64);
            hSize = CreateWindowW(L"EDIT", szBuf, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER, 100, 130, 50, 20, hwnd, NULL, NULL, NULL);

            hCloseCheck = CreateWindowW(L"BUTTON", L"Close App on Launch", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 10, 160, 180, 20, hwnd, NULL, NULL, NULL);
            if (pIcon && pIcon->closeOnLaunch) SendMessage(hCloseCheck, BM_SETCHECK, BST_CHECKED, 0);

            hTermCheck = CreateWindowW(L"BUTTON", L"Show Terminal (cmd /k)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 200, 160, 180, 20, hwnd, NULL, NULL, NULL);
            if (pIcon && pIcon->showTerminal) SendMessage(hTermCheck, BM_SETCHECK, BST_CHECKED, 0);

            CreateWindowW(L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 80, 200, 100, 30, hwnd, (HMENU)IDOK, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE, 200, 200, 100, 30, hwnd, (HMENU)IDCANCEL, NULL, NULL);

            // Subclass all edit controls to handle Enter/Esc
            g_OriginalEditProc = (WNDPROC)SetWindowLongPtr(hName, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);
            SetWindowLongPtr(hPath, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);
            SetWindowLongPtr(hImagePath, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);
            SetWindowLongPtr(hOpenCmd, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);
            SetWindowLongPtr(hSize, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);

            SetWindowPos(hwnd, NULL, (int)g_dlgX, (int)g_dlgY, (int)g_dlgW, (int)g_dlgH, SWP_NOZORDER);
            return 0;
        }
        case WM_SIZE:
        {
            int w = LOWORD(lParam); int h = HIWORD(lParam);
            if (hName) {
                MoveWindow(hName, 100, 10, w - 120, 20, TRUE);
                MoveWindow(hPath, 100, 40, w - 120, 20, TRUE);
                MoveWindow(hImagePath, 100, 70, w - 120, 20, TRUE);
                MoveWindow(hOpenCmd, 100, 100, w - 120, 20, TRUE);
                int btnY = h - 50;
                MoveWindow(GetDlgItem(hwnd, IDOK), w/2 - 110, btnY, 100, 30, TRUE);
                MoveWindow(GetDlgItem(hwnd, IDCANCEL), w/2 + 10, btnY, 100, 30, TRUE);
            }
            return 0;
        }
        case WM_EXITSIZEMOVE:
        {
            RECT rc; GetWindowRect(hwnd, &rc);
            g_dlgX = (float)rc.left; g_dlgY = (float)rc.top;
            g_dlgW = (float)(rc.right - rc.left); g_dlgH = (float)(rc.bottom - rc.top);
            SaveConfig(); return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_RETURN) {
                SendMessage(hwnd, WM_COMMAND, IDOK, 0);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                SendMessage(hwnd, WM_COMMAND, IDCANCEL, 0);
                return 0;
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                if (pIcon) {
                    wchar_t buf[512];
                    GetWindowTextW(hName, buf, 512); pIcon->description = buf;
                    GetWindowTextW(hPath, buf, 512); pIcon->path = buf;
                    GetWindowTextW(hImagePath, buf, 512); pIcon->image_path = buf;
                    GetWindowTextW(hOpenCmd, buf, 512); pIcon->openCommand = buf;
                    GetWindowTextW(hSize, buf, 512); pIcon->size = _wtoi(buf);

                    pIcon->closeOnLaunch = (SendMessage(hCloseCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    pIcon->showTerminal = (SendMessage(hTermCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);

                    if (pIcon->d2dBitmap) { pIcon->d2dBitmap->Release(); pIcon->d2dBitmap = nullptr; }
                    if (pIcon->sourceImage) { delete pIcon->sourceImage; pIcon->sourceImage = nullptr; }
                    if (pIcon->cachedBitmap) { delete pIcon->cachedBitmap; pIcon->cachedBitmap = nullptr; }

                    LoadImageForIcon(*pIcon);
                    pIcon->loadState.store(2);
                    SaveConfig();
                }
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); InvalidateRect(hParentApp, NULL, FALSE); }
                DestroyWindow(hwnd);
            }
            if (LOWORD(wParam) == IDCANCEL) {
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
            DestroyWindow(hwnd); return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent, Icon* icon) {
        hParentApp = parent; pIcon = icon;
        WNDCLASSW wc = { 0 }; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"EditIconDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        EnableWindow(parent, FALSE);
        CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"EditIconDlgClass", L"Edit Icon",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION | WS_THICKFRAME, 
            rc.left + 50, rc.top + 50, 400, 340, parent, NULL, GetModuleHandle(NULL), NULL);
    }
};
HWND EditIconDialog::hName = NULL; HWND EditIconDialog::hPath = NULL; HWND EditIconDialog::hImagePath = NULL;
HWND EditIconDialog::hOpenCmd = NULL; HWND EditIconDialog::hSize = NULL;
HWND EditIconDialog::hCloseCheck = NULL; HWND EditIconDialog::hTermCheck = NULL;
Icon* EditIconDialog::pIcon = nullptr; HWND EditIconDialog::hParentApp = NULL;

// Edit Grid Dialog
class EditGridDialog {
    static HWND hDescription;
    static GridCell* pCell;
    static HWND hParentApp;
public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE:
        {
            CreateWindowW(L"STATIC", L"Description:", WS_CHILD | WS_VISIBLE, 10, 10, 80, 20, hwnd, NULL, NULL, NULL);
            hDescription = CreateWindowW(L"EDIT", pCell ? pCell->description.c_str() : L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 10, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 80, 50, 100, 30, hwnd, (HMENU)IDOK, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE, 200, 50, 100, 30, hwnd, (HMENU)IDCANCEL, NULL, NULL);

            // Subclass edit control to handle Enter/Esc
            SetWindowLongPtr(hDescription, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);

            SetWindowPos(hwnd, NULL, (int)g_dlgX, (int)g_dlgY, 400, 120, SWP_NOZORDER);
            return 0;
        }
        case WM_SIZE:
        {
            int w = LOWORD(lParam); int h = HIWORD(lParam);
            if (hDescription) {
                MoveWindow(hDescription, 100, 10, w - 120, 20, TRUE);
                int btnY = h - 40;
                MoveWindow(GetDlgItem(hwnd, IDOK), w / 2 - 110, btnY, 100, 30, TRUE);
                MoveWindow(GetDlgItem(hwnd, IDCANCEL), w / 2 + 10, btnY, 100, 30, TRUE);
            }
            return 0;
        }
        case WM_EXITSIZEMOVE:
        {
            RECT rc; GetWindowRect(hwnd, &rc);
            g_dlgX = (float)rc.left; g_dlgY = (float)rc.top;
            g_dlgW = (float)(rc.right - rc.left); g_dlgH = (float)(rc.bottom - rc.top);
            SaveConfig(); return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_RETURN) {
                SendMessage(hwnd, WM_COMMAND, IDOK, 0);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                SendMessage(hwnd, WM_COMMAND, IDCANCEL, 0);
                return 0;
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                if (pCell) {
                    wchar_t buf[512];
                    GetWindowTextW(hDescription, buf, 512);
                    pCell->description = buf;
                    SaveConfig();
                }
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); InvalidateRect(hParentApp, NULL, FALSE); }
                DestroyWindow(hwnd);
            }
            if (LOWORD(wParam) == IDCANCEL) {
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
            DestroyWindow(hwnd); return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent, GridCell* cell) {
        hParentApp = parent; pCell = cell;
        WNDCLASSW wc = { 0 }; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"EditGridDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        EnableWindow(parent, FALSE);
        CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"EditGridDlgClass", L"Edit Group",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION | WS_THICKFRAME,
            rc.left + 50, rc.top + 50, 400, 120, parent, NULL, GetModuleHandle(NULL), NULL);
    }
};
HWND EditGridDialog::hDescription = NULL;
GridCell* EditGridDialog::pCell = nullptr;
HWND EditGridDialog::hParentApp = NULL;

// Edit Tab Dialog
class EditTabDialog {
    static HWND hName;
    static int* pTabIndex;
    static HWND hParentApp;
public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE:
        {
            CreateWindowW(L"STATIC", L"Tab Name:", WS_CHILD | WS_VISIBLE, 10, 10, 80, 20, hwnd, NULL, NULL, NULL);
            std::wstring currentName = (pTabIndex && *pTabIndex < g_tabs.size()) ? g_tabs[*pTabIndex].name : L"";
            hName = CreateWindowW(L"EDIT", currentName.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 100, 10, 250, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 80, 50, 100, 30, hwnd, (HMENU)IDOK, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE, 200, 50, 100, 30, hwnd, (HMENU)IDCANCEL, NULL, NULL);

            // Subclass edit control to handle Enter/Esc
            SetWindowLongPtr(hName, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);

            SetWindowPos(hwnd, NULL, (int)g_dlgX, (int)g_dlgY, 400, 120, SWP_NOZORDER);
            return 0;
        }
        case WM_SIZE:
        {
            int w = LOWORD(lParam); int h = HIWORD(lParam);
            if (hName) {
                MoveWindow(hName, 100, 10, w - 120, 20, TRUE);
                int btnY = h - 40;
                MoveWindow(GetDlgItem(hwnd, IDOK), w / 2 - 110, btnY, 100, 30, TRUE);
                MoveWindow(GetDlgItem(hwnd, IDCANCEL), w / 2 + 10, btnY, 100, 30, TRUE);
            }
            return 0;
        }
        case WM_EXITSIZEMOVE:
        {
            RECT rc; GetWindowRect(hwnd, &rc);
            g_dlgX = (float)rc.left; g_dlgY = (float)rc.top;
            g_dlgW = (float)(rc.right - rc.left); g_dlgH = (float)(rc.bottom - rc.top);
            SaveConfig(); return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_RETURN) {
                SendMessage(hwnd, WM_COMMAND, IDOK, 0);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                SendMessage(hwnd, WM_COMMAND, IDCANCEL, 0);
                return 0;
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                if (pTabIndex && *pTabIndex < g_tabs.size()) {
                    wchar_t buf[512];
                    GetWindowTextW(hName, buf, 512);
                    g_tabs[*pTabIndex].name = buf;
                    SaveConfig();
                }
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); InvalidateRect(hParentApp, NULL, FALSE); }
                DestroyWindow(hwnd);
            }
            if (LOWORD(wParam) == IDCANCEL) {
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
            DestroyWindow(hwnd); return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent, int* tabIndex) {
        hParentApp = parent; pTabIndex = tabIndex;
        WNDCLASSW wc = { 0 }; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"EditTabDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        EnableWindow(parent, FALSE);
        CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"EditTabDlgClass", L"Edit Tab Name",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION | WS_THICKFRAME,
            rc.left + 50, rc.top + 50, 400, 120, parent, NULL, GetModuleHandle(NULL), NULL);
    }
};
HWND EditTabDialog::hName = NULL;
int* EditTabDialog::pTabIndex = nullptr;
HWND EditTabDialog::hParentApp = NULL;

#define WM_PYTHON_PATHS_READY (WM_APP + 1)

class SettingsDialog {
    static HWND hPythonCombo, hIconFolder;
    static HWND hParentApp;

    static void LayoutControls(HWND hwnd) {
        RECT rc; GetClientRect(hwnd, &rc);
        int w = rc.right; int h = rc.bottom;
        int editW = w - 155; // label(105) + gap(10) + browse(28) + margins
        int browseX = w - 40;
        MoveWindow(hPythonCombo, 115, 13, editW, 200, TRUE);
        MoveWindow(GetDlgItem(hwnd, 101), browseX, 13, 28, 22, TRUE);
        MoveWindow(hIconFolder, 115, 51, editW, 22, TRUE);
        MoveWindow(GetDlgItem(hwnd, 102), browseX, 51, 28, 22, TRUE);
        int btnY = h - 45;
        MoveWindow(GetDlgItem(hwnd, IDOK),     w/2 - 100, btnY, 90, 28, TRUE);
        MoveWindow(GetDlgItem(hwnd, IDCANCEL), w/2 + 10,  btnY, 90, 28, TRUE);
    }

public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE:
        {
            CreateWindowW(L"STATIC", L"Python-versjon:", WS_CHILD | WS_VISIBLE, 10, 17, 105, 20, hwnd, NULL, NULL, NULL);
            hPythonCombo = CreateWindowW(L"COMBOBOX", NULL,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL,
                115, 13, 300, 200, hwnd, NULL, NULL, NULL);
            CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 420, 13, 28, 22, hwnd, (HMENU)101, NULL, NULL);

            CreateWindowW(L"STATIC", L"Ikonmappe:", WS_CHILD | WS_VISIBLE, 10, 53, 105, 20, hwnd, NULL, NULL, NULL);
            hIconFolder = CreateWindowW(L"EDIT", g_iconFolder.c_str(),
                WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                115, 51, 300, 22, hwnd, NULL, NULL, NULL);
            CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 420, 51, 28, 22, hwnd, (HMENU)102, NULL, NULL);

            CreateWindowW(L"BUTTON", L"Lagre",  WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 120, 95, 90, 28, hwnd, (HMENU)IDOK, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Avbryt", WS_CHILD | WS_VISIBLE, 220, 95, 90, 28, hwnd, (HMENU)IDCANCEL, NULL, NULL);

            // Set current path immediately (no blocking), then detect asynchronously
            if (!g_pythonPath.empty())
                SetWindowTextW(hPythonCombo, g_pythonPath.c_str());
            else
                SetWindowTextW(hPythonCombo, L"Søker...");

            g_OriginalEditProc = (WNDPROC)SetWindowLongPtr(hIconFolder, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);

            // Detect Python installs in background - no blocking on UI thread
            std::thread([hwnd]() {
                auto* paths = new std::vector<std::wstring>(FindPythonInstallations());
                if (!PostMessageW(hwnd, WM_PYTHON_PATHS_READY, 0, (LPARAM)paths))
                    delete paths; // dialog was already closed
            }).detach();

            return 0;
        }
        case WM_PYTHON_PATHS_READY:
        {
            auto* paths = reinterpret_cast<std::vector<std::wstring>*>(lParam);
            SendMessageW(hPythonCombo, CB_RESETCONTENT, 0, 0);
            for (auto& p : *paths)
                SendMessageW(hPythonCombo, CB_ADDSTRING, 0, (LPARAM)p.c_str());
            if (!g_pythonPath.empty())
                SetWindowTextW(hPythonCombo, g_pythonPath.c_str());
            else if (!paths->empty())
                SetWindowTextW(hPythonCombo, (*paths)[0].c_str());
            else
                SetWindowTextW(hPythonCombo, L"");
            delete paths;
            return 0;
        }
        case WM_SIZE:
            if (hPythonCombo) LayoutControls(hwnd);
            return 0;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO* mm = (MINMAXINFO*)lParam;
            mm->ptMinTrackSize = { 400, 170 };
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == 101) {
                OPENFILENAMEW ofn = {};
                wchar_t buf[MAX_PATH] = {};
                GetWindowTextW(hPythonCombo, buf, MAX_PATH);
                ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"Executable\0*.exe\0All Files\0*.*\0";
                ofn.lpstrFile = buf; ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                ofn.lpstrTitle = L"Velg Python-eksekverbar";
                if (GetOpenFileNameW(&ofn)) SetWindowTextW(hPythonCombo, buf);
                return 0;
            }
            if (LOWORD(wParam) == 102) {
                BROWSEINFOW bi = {};
                wchar_t buf[MAX_PATH] = {};
                bi.hwndOwner = hwnd; bi.pszDisplayName = buf;
                bi.lpszTitle = L"Velg ikonmappe"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
                if (pidl) { SHGetPathFromIDListW(pidl, buf); CoTaskMemFree(pidl); SetWindowTextW(hIconFolder, buf); }
                return 0;
            }
            if (LOWORD(wParam) == IDOK) {
                wchar_t buf[MAX_PATH];
                GetWindowTextW(hPythonCombo, buf, MAX_PATH); g_pythonPath = buf;
                GetWindowTextW(hIconFolder, buf, MAX_PATH); g_iconFolder = buf;
                SaveConfig();
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); InvalidateRect(hParentApp, NULL, FALSE); }
                DestroyWindow(hwnd);
            }
            if (LOWORD(wParam) == IDCANCEL) {
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) { SendMessage(hwnd, WM_COMMAND, IDCANCEL, 0); return 0; }
            return 0;
        case WM_CLOSE:
            if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
            DestroyWindow(hwnd); return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent) {
        hParentApp = parent;
        WNDCLASSW wc = {}; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"SettingsDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        g_mouseInClient = false; // prevent physics from keeping alive while dialog is open
        EnableWindow(parent, FALSE);
        CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"SettingsDlgClass", L"Innstillinger",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION | WS_THICKFRAME,
            rc.left + 80, rc.top + 80, 560, 170, parent, NULL, GetModuleHandle(NULL), NULL);
    }
};
HWND SettingsDialog::hPythonCombo = NULL;
HWND SettingsDialog::hIconFolder = NULL;
HWND SettingsDialog::hParentApp = NULL;

class PythonErrorDialog {
    static HWND hEdit;

    static void LayoutControls(HWND hwnd) {
        RECT rc; GetClientRect(hwnd, &rc);
        int w = rc.right; int h = rc.bottom;
        if (HWND h200 = GetDlgItem(hwnd, 200)) MoveWindow(h200, 10, 10, w - 20, 22, TRUE);
        if (HWND h202 = GetDlgItem(hwnd, 202)) MoveWindow(h202, 10, 38, w - 20, h - 90, TRUE);
        if (HWND h201 = GetDlgItem(hwnd, 201)) MoveWindow(h201, 10, h - 42, 120, 28, TRUE);
        if (HWND hC   = GetDlgItem(hwnd, IDCANCEL)) MoveWindow(hC, w - 130, h - 42, 120, 28, TRUE);
    }

public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE:
        {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            auto* info = reinterpret_cast<PyErrorInfo*>(cs->lpCreateParams);

            std::wstring header = info->version.empty() ? L"Python-feil" : info->version;
            if (!info->script.empty()) {
                size_t slash = info->script.find_last_of(L"\\/");
                std::wstring fname = (slash != std::wstring::npos) ? info->script.substr(slash + 1) : info->script;
                header += L"   \u2022   " + fname;
            }
            CreateWindowW(L"STATIC", header.c_str(),
                WS_CHILD | WS_VISIBLE, 10, 10, 560, 22, hwnd, (HMENU)200, NULL, NULL);

            hEdit = CreateWindowW(L"EDIT", info->output.c_str(),
                WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_HSCROLL |
                ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
                10, 38, 560, 280, hwnd, (HMENU)202, NULL, NULL);
            SendMessageW(hEdit, EM_SETLIMITTEXT, 0, 0); // no text limit
            HFONT hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                FIXED_PITCH | FF_MODERN, L"Consolas");
            SendMessage(hEdit, WM_SETFONT, (WPARAM)hFont, TRUE);

            CreateWindowW(L"BUTTON", L"Kopier alt", WS_CHILD | WS_VISIBLE,
                10, 330, 120, 28, hwnd, (HMENU)201, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Lukk", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                470, 330, 120, 28, hwnd, (HMENU)IDCANCEL, NULL, NULL);

            SetFocus(hEdit); // give keyboard focus so Ctrl+A / Ctrl+C work immediately
            SendMessageW(hEdit, EM_SETSEL, 0, -1); // select all on open
            return 0;
        }
        case WM_SIZE:
            LayoutControls(hwnd);
            return 0;
        case WM_GETMINMAXINFO:
        {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lParam);
            mm->ptMinTrackSize = { 400, 300 };
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == 201) { // Kopier alt
                int len = GetWindowTextLengthW(hEdit);
                if (len > 0 && OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (len + 1) * sizeof(wchar_t));
                    if (hMem) {
                        GetWindowTextW(hEdit, (wchar_t*)GlobalLock(hMem), len + 1);
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    }
                    CloseClipboard();
                }
                return 0;
            }
            if (LOWORD(wParam) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
            if (wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                // Ctrl+A on the dialog frame → select all text in edit
                SendMessageW(hEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            hEdit = NULL; return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent, PyErrorInfo* info) {
        WNDCLASSW wc = {}; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"PyErrorDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        // Non-modal: parent stays interactive
        CreateWindowExW(WS_EX_TOPMOST, L"PyErrorDlgClass", L"Python-feil",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION | WS_THICKFRAME,
            rc.left + 60, rc.top + 60, 620, 430, parent, NULL, GetModuleHandle(NULL), (LPVOID)info);
    }
};
HWND PythonErrorDialog::hEdit = NULL;

class PipInstallDialog {
    static HWND hParentApp;
    static std::wstring s_pyExe;
    static std::vector<std::wstring> s_packages;
    static std::wstring s_script;
    static PyErrorInfo* s_errorInfo;
    static bool s_useReqFile;
public:
    static LRESULT CALLBACK DlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
        switch (uMsg) {
        case WM_CREATE:
        {
            const wchar_t* header = s_useReqFile
                ? L"Avhengigheter fra requirements.txt:"
                : L"Følgende Python-pakker mangler:";
            CreateWindowW(L"STATIC", header,
                WS_CHILD | WS_VISIBLE, 10, 10, 390, 20, hwnd, NULL, NULL, NULL);

            std::wstring pkgList;
            for (auto& p : s_packages) pkgList += L"  \u2022  " + p + L"\r\n";
            CreateWindowW(L"EDIT", pkgList.c_str(),
                WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_READONLY | ES_NOHIDESEL,
                10, 34, 390, 55, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"STATIC", L"Vil du installere dem med pip og kjøre programmet på nytt?",
                WS_CHILD | WS_VISIBLE, 10, 100, 390, 20, hwnd, NULL, NULL, NULL);

            CreateWindowW(L"BUTTON", L"Installer og kjør på nytt",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                10, 130, 185, 28, hwnd, (HMENU)301, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Vis feilmelding",
                WS_CHILD | WS_VISIBLE,
                203, 130, 110, 28, hwnd, (HMENU)302, NULL, NULL);
            CreateWindowW(L"BUTTON", L"Avbryt",
                WS_CHILD | WS_VISIBLE,
                321, 130, 80, 28, hwnd, (HMENU)IDCANCEL, NULL, NULL);
            return 0;
        }
        case WM_COMMAND:
        {
            if (LOWORD(wParam) == 301) { // Installer og kjør på nytt
                wchar_t wd[MAX_PATH] = {};
                if (!s_script.empty()) {
                    wcscpy_s(wd, s_script.c_str());
                    PathRemoveFileSpecW(wd);
                }
                std::wstring pipCmd;
                if (s_useReqFile) {
                    std::wstring reqFile = std::wstring(wd) + L"\\requirements.txt";
                    pipCmd = L"\"" + s_pyExe + L"\" -m pip install -r \"" + reqFile + L"\"";
                } else {
                    std::wstring pkgs;
                    for (auto& p : s_packages) pkgs += L" " + p;
                    pipCmd = L"\"" + s_pyExe + L"\" -m pip install" + pkgs;
                }
                std::wstring cmd = L"/k chcp 65001 >nul && " + pipCmd;
                if (!s_script.empty())
                    cmd += L" && echo. && echo  --- Starter programmet... --- && \""
                        + s_pyExe + L"\" -X utf8 \"" + s_script + L"\"";
                ShellExecuteW(NULL, L"open", L"cmd.exe", cmd.c_str(),
                    wd[0] ? wd : NULL, SW_SHOWNORMAL);
                delete s_errorInfo; s_errorInfo = nullptr;
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wParam) == 302) { // Vis feilmelding
                auto* info = s_errorInfo; s_errorInfo = nullptr;
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd);
                if (info && !info->output.empty()) { PythonErrorDialog::Show(hParentApp, info); delete info; }
                else { if (info) delete info; }
                return 0;
            }
            if (LOWORD(wParam) == IDCANCEL) {
                delete s_errorInfo; s_errorInfo = nullptr;
                if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
                DestroyWindow(hwnd); return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) { SendMessage(hwnd, WM_COMMAND, IDCANCEL, 0); return 0; }
            break;
        case WM_CLOSE:
            delete s_errorInfo; s_errorInfo = nullptr;
            if (hParentApp) { EnableWindow(hParentApp, TRUE); SetActiveWindow(hParentApp); }
            DestroyWindow(hwnd); return 0;
        }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    static void Show(HWND parent, PyErrorInfo* info) {
        hParentApp = parent;
        s_pyExe = info->pyExe;
        s_packages = info->missingPackages;
        s_script = info->script;
        s_useReqFile = info->hasRequirementsTxt;
        s_errorInfo = info;
        WNDCLASSW wc = {}; wc.lpfnWndProc = DlgProc; wc.hInstance = GetModuleHandle(NULL);
        wc.lpszClassName = L"PipInstallDlgClass"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc; GetWindowRect(parent, &rc);
        EnableWindow(parent, FALSE);
        CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, L"PipInstallDlgClass", L"Manglende pakker",
            WS_VISIBLE | WS_SYSMENU | WS_CAPTION,
            rc.left + 100, rc.top + 100, 420, 210, parent, NULL, GetModuleHandle(NULL), NULL);
    }
};
HWND PipInstallDialog::hParentApp = NULL;
std::wstring PipInstallDialog::s_pyExe;
std::vector<std::wstring> PipInstallDialog::s_packages;
std::wstring PipInstallDialog::s_script;
PyErrorInfo* PipInstallDialog::s_errorInfo = nullptr;
bool PipInstallDialog::s_useReqFile = false;

// --- Implementation ---

std::wstring stringToWstring(const std::string& str) {
    if (str.empty()) return std::wstring();
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, &str[0], (int)str.size(), NULL, 0);
    std::wstring wstrTo(size_needed, 0); MultiByteToWideChar(CP_UTF8, 0, &str[0], (int)str.size(), &wstrTo[0], size_needed);
    return wstrTo;
}

std::string wstringToString(const std::wstring& wstr) {
    if (wstr.empty()) return std::string();
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string strTo(size_needed, 0); WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), &strTo[0], size_needed, NULL, NULL);
    return strTo;
}

std::wstring GetExePath() {
    static std::wstring cached;
    if (!cached.empty()) return cached;
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD len = 0;
    while (true) {
        len = GetModuleFileNameW(NULL, buffer.data(), (DWORD)buffer.size());
        if (len == 0) return L".";
        if (len < buffer.size() - 1) break;
        buffer.resize(buffer.size() * 2);
    }
    std::wstring path(buffer.data(), len);
    size_t pos = path.find_last_of(L"\\/");
    cached = (pos != std::wstring::npos) ? path.substr(0, pos) : L".";
    return cached;
}

std::wstring ReadUtf8TextFile(const std::wstring& path) {
    FILE* file = _wfopen(path.c_str(), L"rb");
    if (!file) return L"";
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return L"";
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        return L"";
    }
    rewind(file);
    std::string bytes((size_t)size, '\0');
    size_t read = fread(bytes.data(), 1, bytes.size(), file);
    fclose(file);
    bytes.resize(read);

    if (bytes.size() >= 3 &&
        (unsigned char)bytes[0] == 0xEF &&
        (unsigned char)bytes[1] == 0xBB &&
        (unsigned char)bytes[2] == 0xBF) {
        bytes.erase(0, 3);
    }
    return stringToWstring(bytes);
}

bool WriteUtf8TextFile(const std::wstring& path, const std::string& content) {
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file) return false;
    const unsigned char utf8Bom[] = { 0xEF, 0xBB, 0xBF };
    bool ok = fwrite(utf8Bom, 1, sizeof(utf8Bom), file) == sizeof(utf8Bom);
    if (ok && !content.empty()) {
        ok = fwrite(content.data(), 1, content.size(), file) == content.size();
    }
    fclose(file);
    return ok;
}

void EnableHighResolutionTimer() {
    if (!g_highResTimerRequested) {
        timeBeginPeriod(1);
        g_highResTimerRequested = true;
    }
}

void DisableHighResolutionTimer() {
    if (g_highResTimerRequested) {
        timeEndPeriod(1);
        g_highResTimerRequested = false;
    }
}

void WaitForIconLoadsToFinish() {
    std::unique_lock<std::mutex> lock(g_iconLoadWaitMutex);
    g_iconLoadWaitCv.wait(lock, [] { return g_activeIconLoads.load() == 0; });
}

void ValidateWindowPlacement() {
    if (g_winW < 320.0f) g_winW = 320.0f;
    if (g_winH < 240.0f) g_winH = 240.0f;

    RECT desired = {
        (LONG)g_winX,
        (LONG)g_winY,
        (LONG)(g_winX + g_winW),
        (LONG)(g_winY + g_winH)
    };
    HMONITOR monitor = MonitorFromRect(&desired, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return;

    RECT work = mi.rcWork;
    float maxW = (float)(work.right - work.left);
    float maxH = (float)(work.bottom - work.top);
    if (g_winW > maxW) g_winW = maxW;
    if (g_winH > maxH) g_winH = maxH;

    if (g_winX < work.left) g_winX = (float)work.left;
    if (g_winY < work.top) g_winY = (float)work.top;
    if (g_winX + g_winW > work.right) g_winX = (float)(work.right - g_winW);
    if (g_winY + g_winH > work.bottom) g_winY = (float)(work.bottom - g_winH);
}

void ShowMainWindowWhenReady(HWND hwnd) {
    if (g_windowShown || !IsWindow(hwnd)) return;
    int showCmd = g_initialShowCmd;
    if (showCmd == SW_HIDE) showCmd = SW_SHOWNORMAL;
    ShowWindow(hwnd, showCmd);
    g_windowShown = true;
}

std::vector<std::wstring> FindPythonInstallations() {
    std::vector<std::wstring> results;

    // 1. py.exe launcher: add it directly, then run --list-paths for all registered installs
    wchar_t pyLauncher[MAX_PATH] = {};
    if (SearchPathW(NULL, L"py.exe", NULL, MAX_PATH, pyLauncher, NULL) > 0) {
        results.push_back(std::wstring(pyLauncher));
        HANDLE hRead, hWrite;
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
        if (CreatePipe(&hRead, &hWrite, &sa, 0)) {
            STARTUPINFOW si = {};
            si.cb = sizeof(si); si.hStdOutput = hWrite; si.hStdError = hWrite;
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = {};
            std::wstring cmd = std::wstring(pyLauncher) + L" --list-paths";
            if (CreateProcessW(NULL, &cmd[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
                CloseHandle(hWrite); hWrite = NULL;
                WaitForSingleObject(pi.hProcess, 5000);
                char buf[4096] = {};
                DWORD nRead = 0;
                ReadFile(hRead, buf, sizeof(buf) - 1, &nRead, NULL);
                CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
                std::istringstream ss(std::string(buf, nRead));
                std::string line;
                while (std::getline(ss, line)) {
                    size_t pos = line.find(":\\");
                    if (pos != std::string::npos && pos > 0) {
                        std::string p = line.substr(pos - 1);
                        while (!p.empty() && (p.back() == '\r' || p.back() == '\n' || p.back() == ' ')) p.pop_back();
                        std::wstring wp = stringToWstring(p);
                        if (GetFileAttributesW(wp.c_str()) != INVALID_FILE_ATTRIBUTES)
                            if (std::find(results.begin(), results.end(), wp) == results.end())
                                results.push_back(wp);
                    }
                }
            } else { CloseHandle(hWrite); }
            CloseHandle(hRead);
        }
    }

    // 2. python.exe / python3.exe on PATH
    const wchar_t* pyNames[] = { L"python.exe", L"python3.exe" };
    for (const wchar_t* name : pyNames) {
        wchar_t buf[MAX_PATH] = {};
        if (SearchPathW(NULL, name, NULL, MAX_PATH, buf, NULL) > 0) {
            std::wstring wp = buf;
            if (std::find(results.begin(), results.end(), wp) == results.end())
                results.push_back(wp);
        }
    }

    // 3. %LOCALAPPDATA%\Programs\Python\Python3*\python.exe
    wchar_t localAppData[MAX_PATH] = {};
    if (SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localAppData) == S_OK) {
        std::wstring base = std::wstring(localAppData) + L"\\Programs\\Python\\";
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW((base + L"Python*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    std::wstring p = base + fd.cFileName + L"\\python.exe";
                    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
                        if (std::find(results.begin(), results.end(), p) == results.end())
                            results.push_back(p);
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // 4. C:\Python3* directories
    WIN32_FIND_DATAW fd2 = {};
    HANDLE h2 = FindFirstFileW(L"C:\\Python3*", &fd2);
    if (h2 != INVALID_HANDLE_VALUE) {
        do {
            if (fd2.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::wstring p = std::wstring(L"C:\\") + fd2.cFileName + L"\\python.exe";
                if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
                    if (std::find(results.begin(), results.end(), p) == results.end())
                        results.push_back(p);
            }
        } while (FindNextFileW(h2, &fd2));
        FindClose(h2);
    }

    return results;
}

std::wstring GetPythonVersion(const std::wstring& pyExe) {
    HANDLE hRead, hWrite;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return L"";
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {};
    si.cb = sizeof(si); si.hStdOutput = hWrite; si.hStdError = hWrite;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = L"\"" + pyExe + L"\" --version";
    std::wstring result;
    if (CreateProcessW(NULL, &cmd[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(hWrite); hWrite = NULL;
        WaitForSingleObject(pi.hProcess, 3000);
        char buf[256] = {}; DWORD n = 0;
        ReadFile(hRead, buf, sizeof(buf) - 1, &n, NULL);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        if (n > 0) {
            std::string s(buf, n);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
            result = stringToWstring(s);
        }
    } else { CloseHandle(hWrite); }
    CloseHandle(hRead);
    return result;
}

std::vector<std::wstring> ExtractMissingPackages(const std::string& rawOutput) {
    // Operate on raw bytes — module names are ASCII so no encoding issues
    std::vector<std::wstring> packages;
    const std::string marker = "No module named '";
    size_t pos = 0;
    while ((pos = rawOutput.find(marker, pos)) != std::string::npos) {
        pos += marker.size();
        size_t end = rawOutput.find('\'', pos);
        if (end != std::string::npos) {
            std::string mod = rawOutput.substr(pos, end - pos);
            size_t dot = mod.find('.');
            if (dot != std::string::npos) mod = mod.substr(0, dot);
            if (!mod.empty()) {
                std::wstring wmod(mod.begin(), mod.end()); // ASCII-safe
                if (std::find(packages.begin(), packages.end(), wmod) == packages.end())
                    packages.push_back(wmod);
            }
        }
    }
    return packages;
}

std::vector<std::wstring> ParseRequirementsTxt(const std::wstring& dir) {
    std::vector<std::wstring> packages;
    std::wstring path = dir + L"\\requirements.txt";
    std::wstring content = ReadUtf8TextFile(path);
    if (content.empty()) return packages;
    std::wistringstream stream(content);
    std::wstring line;
    while (std::getline(stream, line)) {
        if (line.empty() || line[0] == '#' || line[0] == '-') continue;
        // Strip version constraints (>=, <=, ==, etc.) and trailing comments
        size_t end = line.find_first_of(L">=<!~;# \t\r\n");
        std::wstring pkg = (end != std::wstring::npos) ? line.substr(0, end) : line;
        while (!pkg.empty() && (pkg.back() == L' ' || pkg.back() == L'\t')) pkg.pop_back();
        if (!pkg.empty()) packages.push_back(pkg);
    }
    return packages;
}

void ClearData() {
    for (auto& tab : g_tabs) {
        for (auto& icon : tab.icons) {
            if (icon.d2dBitmap) { icon.d2dBitmap->Release(); icon.d2dBitmap = nullptr; }
            if (icon.sourceImage) delete icon.sourceImage;
            if (icon.cachedBitmap) delete icon.cachedBitmap;
        }
    }
    g_tabs.clear();
}

bool IsImageFile(const std::wstring& path) {
    std::wstring ext = path.substr(path.find_last_of(L".") + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return (ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"bmp" || ext == L"gif" || ext == L"webp");
}

// Resolve .lnk shortcut to get target path
std::wstring ResolveLnkTarget(const std::wstring& lnkPath) {
    std::wstring target;

    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (LPVOID*)&psl);

    if (SUCCEEDED(hr)) {
        IPersistFile* ppf = nullptr;
        hr = psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf);

        if (SUCCEEDED(hr)) {
            hr = ppf->Load(lnkPath.c_str(), STGM_READ);

            if (SUCCEEDED(hr)) {
                wchar_t szTarget[MAX_PATH];
                hr = psl->GetPath(szTarget, MAX_PATH, NULL, 0);

                if (SUCCEEDED(hr) && szTarget[0] != '\0') {
                    target = szTarget;
                }
            }
            ppf->Release();
        }
        psl->Release();
    }

    return target;
}

HICON ExtractHighResIcon(const std::wstring& path) {
    // Try to extract the highest resolution icon from any file
    HICON hIcon = NULL;

    if (PathFileExistsW(path.c_str())) {
        std::wstring targetPath = path;

        // If it's a .lnk file, resolve to target
        std::wstring ext = path.substr(path.find_last_of(L".") + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == L"lnk") {
            std::wstring resolved = ResolveLnkTarget(path);
            if (!resolved.empty() && PathFileExistsW(resolved.c_str())) {
                targetPath = resolved;
            }
        }

        // Try PrivateExtractIcons first for ALL file types (not just .exe/.lnk)
        // This gives us the best quality icon
        UINT iconId;

        // Try 256x256 first
        UINT count = PrivateExtractIconsW(targetPath.c_str(), 0, 256, 256, &hIcon, &iconId, 1, 0);
        if (count > 0 && hIcon != NULL) {
            return hIcon;
        }

        // Try 128x128
        count = PrivateExtractIconsW(targetPath.c_str(), 0, 128, 128, &hIcon, &iconId, 1, 0);
        if (count > 0 && hIcon != NULL) {
            return hIcon;
        }

        // Try 64x64
        count = PrivateExtractIconsW(targetPath.c_str(), 0, 64, 64, &hIcon, &iconId, 1, 0);
        if (count > 0 && hIcon != NULL) {
            return hIcon;
        }

        // Fallback to regular large icon
        SHFILEINFOW sfi = { 0 };
        SHGetFileInfoW(targetPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON);
        if (sfi.hIcon) {
            hIcon = sfi.hIcon;
        }
    } else {
        // For non-existing files, get icon by extension
        std::wstring ext;
        size_t dotPos = path.find_last_of(L".");
        if (dotPos != std::wstring::npos) {
            ext = path.substr(dotPos);
        }

        if (!ext.empty()) {
            SHFILEINFOW sfi = { 0 };
            SHGetFileInfoW(ext.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                          SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
            if (sfi.hIcon) {
                hIcon = sfi.hIcon;
            }
        }
    }

    return hIcon;
}

Image* IconToGdiplusImage(HICON hIcon) {
    if (!hIcon) return nullptr;

    // Get icon info to extract dimensions
    ICONINFO iconInfo;
    if (!GetIconInfo(hIcon, &iconInfo)) {
        return nullptr;
    }

    // Get bitmap dimensions
    BITMAP bm;
    GetObject(iconInfo.hbmColor ? iconInfo.hbmColor : iconInfo.hbmMask, sizeof(BITMAP), &bm);
    int width = bm.bmWidth;
    int height = iconInfo.hbmColor ? bm.bmHeight : bm.bmHeight / 2;

    // Clean up icon info
    if (iconInfo.hbmColor) DeleteObject(iconInfo.hbmColor);
    if (iconInfo.hbmMask) DeleteObject(iconInfo.hbmMask);

    // Create a 32bpp ARGB bitmap to preserve alpha channel
    Bitmap* bitmap = new Bitmap(width, height, PixelFormat32bppARGB);
    if (!bitmap || bitmap->GetLastStatus() != Ok) {
        if (bitmap) delete bitmap;
        return nullptr;
    }

    // Draw icon onto bitmap with proper alpha blending
    Graphics* g = Graphics::FromImage(bitmap);
    g->Clear(Color(0, 0, 0, 0)); // Transparent background

    HDC hdc = g->GetHDC();
    DrawIconEx(hdc, 0, 0, hIcon, width, height, 0, NULL, DI_NORMAL);
    g->ReleaseHDC(hdc);

    delete g;

    return bitmap;
}

void LoadImageForIcon(Icon& icon) {
    // 0. If path is a .lnk file, resolve to target and update icon.path
    if (!icon.path.empty()) {
        std::wstring ext = icon.path.substr(icon.path.find_last_of(L".") + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == L"lnk") {
            std::wstring resolved = ResolveLnkTarget(icon.path);
            if (!resolved.empty() && PathFileExistsW(resolved.c_str())) {
                icon.path = resolved; // Update path to target
            }
        }
    }

    // 1. Load Source Image from image_path (explicit custom icon)
    if (!icon.image_path.empty()) {
        if (PathFileExistsW(icon.image_path.c_str())) icon.sourceImage = new Image(icon.image_path.c_str());
        else {
             std::wstring full = GetExePath() + L"\\" + icon.image_path;
             if (PathFileExistsW(full.c_str())) icon.sourceImage = new Image(full.c_str());
        }
    }

    // 2. If path is an image file, use it directly
    if (!icon.sourceImage && !icon.path.empty()) {
        if (IsImageFile(icon.path)) {
            icon.sourceImage = new Image(icon.path.c_str());
        }
    }

    // 3. Try custom icons from Ikoner folder based on extension
    if (!icon.sourceImage && !icon.path.empty()) {
        std::wstring ext = icon.path.substr(icon.path.find_last_of(L".") + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

        std::wstring defaultIconName = L"";
        if (ext == L"xlsx" || ext == L"xls") defaultIconName = L"excel.png";
        else if (ext == L"docx" || ext == L"doc") defaultIconName = L"word.png";
        else if (ext == L"py") defaultIconName = L"python.png";
        else if (ext == L"txt") defaultIconName = L"text.png";
        else if (ext == L"bat" || ext == L"cmd") defaultIconName = L"terminal.png";
        else if (ext == L"pdf") defaultIconName = L"pdf.png";
        else if (ext == L"md") defaultIconName = L"obsidian.png";

        if (!defaultIconName.empty()) {
            std::wstring exeDir = GetExePath();
            std::wstring fullPath = exeDir + L"\\" + g_iconFolder + L"\\" + defaultIconName;
            if (PathFileExistsW(fullPath.c_str())) {
                icon.sourceImage = new Image(fullPath.c_str());
            }
        }
    }

    // 4. Extract system icon for any file type (high-res Windows icon)
    if (!icon.sourceImage && !icon.path.empty()) {
        HICON hIcon = ExtractHighResIcon(icon.path);
        if (hIcon) {
            icon.sourceImage = IconToGdiplusImage(hIcon);
            DestroyIcon(hIcon);
        }
    }

    // 5. Last resort: generic folder icon
    if (!icon.sourceImage) {
        std::wstring exeDir = GetExePath();
        std::wstring fullPath = exeDir + L"\\" + g_iconFolder + L"\\folder.png";
        if (PathFileExistsW(fullPath.c_str())) {
            icon.sourceImage = new Image(fullPath.c_str());
        }
    }

    // 6. Generate CachedRenderBitmap at target size
    if (icon.sourceImage && icon.sourceImage->GetLastStatus() == Ok) {
        float drawSize = (float)icon.size;
        
        // Aspect Ratio
        float imgW = (float)icon.sourceImage->GetWidth();
        float imgH = (float)icon.sourceImage->GetHeight();
        float ratio = imgW / imgH;
        float finalW = drawSize; float finalH = drawSize;
        if (ratio > 1.0f) finalH = drawSize / ratio; else finalW = drawSize * ratio;

        icon.cachedBitmap = new Bitmap((int)finalW, (int)finalH, PixelFormat32bppARGB);
        Graphics g(icon.cachedBitmap);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(icon.sourceImage, 0, 0, (int)finalW, (int)finalH);
    }
}

void LoadConfig() {
    g_iconLoadGeneration.fetch_add(1);
    WaitForIconLoadsToFinish();
    ClearData();
    // Reverted logging for final version clean output
    std::wstring exeDir = GetExePath();
    std::wstring fullPath = exeDir + L"\\menyapp_config.json";
    std::wstring jsonWide = ReadUtf8TextFile(fullPath);
    if (jsonWide.empty()) jsonWide = ReadUtf8TextFile(L"menyapp_config.json");

    if (!jsonWide.empty()) {
        std::string jsonStr = wstringToString(jsonWide);
        TinyJson::Parser parser(jsonStr); auto root = parser.parse();

        if (root && root->is_object()) {
            if (root->get("WindowX")) g_winX = (float)root->get("WindowX")->as_number();
            if (root->get("WindowY")) g_winY = (float)root->get("WindowY")->as_number();
            if (root->get("WindowW")) g_winW = (float)root->get("WindowW")->as_number();
            if (root->get("WindowH")) g_winH = (float)root->get("WindowH")->as_number();

            if (root->get("EditDialogX")) g_dlgX = (float)root->get("EditDialogX")->as_number();
            if (root->get("EditDialogY")) g_dlgY = (float)root->get("EditDialogY")->as_number();
            if (root->get("EditDialogW")) g_dlgW = (float)root->get("EditDialogW")->as_number();
            if (root->get("EditDialogH")) g_dlgH = (float)root->get("EditDialogH")->as_number();

            if (root->get("PythonPath")) g_pythonPath = stringToWstring(root->get("PythonPath")->as_string());
            if (root->get("IconFolder")) g_iconFolder = stringToWstring(root->get("IconFolder")->as_string());

            auto tabsArr = root->get("Tabs");
            if (tabsArr && tabsArr->is_array()) {
                for (size_t t = 0; t < tabsArr->size(); t++) {
                    auto tabObj = tabsArr->get(t);
                    if (!tabObj) continue;
                    Tab newTab; newTab.name = tabObj->get("Name") ? stringToWstring(tabObj->get("Name")->as_string()) : L"Fane";

                    auto iconsArr = tabObj->get("Icons"); auto gridArr = tabObj->get("GridCells");
                    if (iconsArr && iconsArr->is_array()) {
                        for (size_t i = 0; i < iconsArr->size(); i++) {
                             auto item = iconsArr->get(i); if (!item) continue;
                             Icon icon;
                             icon.x = (float)item->get("X")->as_number();
                             icon.y = (float)item->get("Y")->as_number();
                             icon.path = stringToWstring(item->get("Path")->as_string());
                             icon.description = stringToWstring(item->get("Description")->as_string());
                             icon.image_path = stringToWstring(item->get("ImagePath")->as_string());
                             icon.size = (int)item->get("Size")->as_number(); if (icon.size == 0) icon.size = 64;
                             auto openCmdVal = item->get("OpenCommand"); if (openCmdVal) icon.openCommand = stringToWstring(openCmdVal->as_string());
                             auto closeVal = item->get("CloseMenyAppOnLaunch"); icon.closeOnLaunch = closeVal ? closeVal->as_bool() : false;
                             auto termVal = item->get("ShowTerminal"); icon.showTerminal = termVal ? termVal->as_bool() : false;
                             // Don't load image here - lazy load on first paint for faster startup
                             newTab.icons.push_back(icon);
                        }
                    }
                    if (gridArr && gridArr->is_array()) {
                        for (size_t g = 0; g < gridArr->size(); g++) {
                             auto item = gridArr->get(g); if (!item) continue;
                             GridCell cell;
                             cell.x = (float)item->get("X")->as_number();
                             cell.y = (float)item->get("Y")->as_number();
                             cell.width = (float)item->get("Width")->as_number();
                             cell.height = (float)item->get("Height")->as_number();
                             cell.description = stringToWstring(item->get("Description")->as_string());
                             newTab.gridCells.push_back(cell);
                        }
                    }
                    g_tabs.push_back(newTab);
                }
            }
        }
    }

    if (g_tabs.empty()) { g_tabs.push_back({L"Fane 1"}); }
    ValidateWindowPlacement();
}

void SaveConfig() {
    auto root = std::make_shared<TinyJson::Object>();
    root->fields["WindowX"] = std::make_shared<TinyJson::Number>(g_winX);
    root->fields["WindowY"] = std::make_shared<TinyJson::Number>(g_winY);
    root->fields["WindowW"] = std::make_shared<TinyJson::Number>(g_winW);
    root->fields["WindowH"] = std::make_shared<TinyJson::Number>(g_winH);
    root->fields["EditDialogX"] = std::make_shared<TinyJson::Number>(g_dlgX);
    root->fields["EditDialogY"] = std::make_shared<TinyJson::Number>(g_dlgY);
    root->fields["EditDialogW"] = std::make_shared<TinyJson::Number>(g_dlgW);
    root->fields["EditDialogH"] = std::make_shared<TinyJson::Number>(g_dlgH);
    root->fields["PythonPath"] = std::make_shared<TinyJson::String>(wstringToString(g_pythonPath));
    root->fields["IconFolder"] = std::make_shared<TinyJson::String>(wstringToString(g_iconFolder));

    auto tabsArr = std::make_shared<TinyJson::Array>();
    for (const auto& tab : g_tabs) {
        auto tabObj = std::make_shared<TinyJson::Object>();
        tabObj->fields["Name"] = std::make_shared<TinyJson::String>(wstringToString(tab.name));
        auto iconsArr = std::make_shared<TinyJson::Array>();
        for (const auto& icon : tab.icons) {
            auto iconObj = std::make_shared<TinyJson::Object>();
            iconObj->fields["X"] = std::make_shared<TinyJson::Number>(icon.x);
            iconObj->fields["Y"] = std::make_shared<TinyJson::Number>(icon.y);
            iconObj->fields["Path"] = std::make_shared<TinyJson::String>(wstringToString(icon.path));
            iconObj->fields["Description"] = std::make_shared<TinyJson::String>(wstringToString(icon.description));
            iconObj->fields["ImagePath"] = std::make_shared<TinyJson::String>(wstringToString(icon.image_path));
            iconObj->fields["Size"] = std::make_shared<TinyJson::Number>(icon.size);
            iconObj->fields["OpenCommand"] = std::make_shared<TinyJson::String>(wstringToString(icon.openCommand));
            iconObj->fields["CloseMenyAppOnLaunch"] = std::make_shared<TinyJson::Bool>(icon.closeOnLaunch);
            iconObj->fields["ShowTerminal"] = std::make_shared<TinyJson::Bool>(icon.showTerminal);
            iconsArr->elements.push_back(iconObj);
        }
        tabObj->fields["Icons"] = iconsArr;
        auto gridArr = std::make_shared<TinyJson::Array>();
        for (const auto& cell : tab.gridCells) {
            auto cellObj = std::make_shared<TinyJson::Object>();
            cellObj->fields["X"] = std::make_shared<TinyJson::Number>(cell.x);
            cellObj->fields["Y"] = std::make_shared<TinyJson::Number>(cell.y);
            cellObj->fields["Width"] = std::make_shared<TinyJson::Number>(cell.width);
            cellObj->fields["Height"] = std::make_shared<TinyJson::Number>(cell.height);
            cellObj->fields["Description"] = std::make_shared<TinyJson::String>(wstringToString(cell.description));
            gridArr->elements.push_back(cellObj);
        }
        tabObj->fields["GridCells"] = gridArr;
        tabsArr->elements.push_back(tabObj);
    }
    root->fields["Tabs"] = tabsArr;
    std::wstring exeDir = GetExePath();
    std::wstring fullPath = exeDir + L"\\menyapp_config.json";
    WriteUtf8TextFile(fullPath, root->stringify(0));
}

// --- UI Logic ---
#define ID_MENU_RELOAD 9001
#define ID_MENU_EXIT   9002
#define ID_MENU_DELETE 9003
#define ID_MENU_EDIT   9004
#define ID_MENU_START_DRAW 9005
#define ID_MENU_DELETE_GRID 9006
#define ID_MENU_EDIT_GRID 9007
#define ID_MENU_EDIT_TAB 9008
#define ID_MENU_SETTINGS 9009
#define ID_MENU_DUPLICATE 9010
#define ID_MENU_OPEN_VSCODE 9011
#define ID_ANIM_TIMER 1

enum DragMode { DRAG_NONE, DRAG_ICON, DRAG_GRID };
DragMode g_dragMode = DRAG_NONE;
int g_dragIndex = -1;
bool g_placingDuplicate = false;
Icon g_duplicateIconData;
int g_rightClickedTab = -1;
int g_dragSourceTab = -1;  // Which tab the drag started from
int g_hoverTab = -1;        // Which tab we're hovering over
DWORD g_hoverStartTime = 0; // When we started hovering
const DWORD TAB_SWITCH_DELAY = 500; // 500ms delay before switching
float g_offX, g_offY;
const int TITLE_BAR_HEIGHT = 40;
const int TAB_HEIGHT = 35;

// Keyboard navigation
int g_selectedIconIndex = -1;  // Currently selected icon via keyboard
DWORD g_lastKeyboardActivity = 0; // Last keyboard navigation time
const DWORD KEYBOARD_SELECTION_TIMEOUT = 5000; // 5 seconds
bool g_showDebugSegments = false; // DEBUG: Show angle segments and scores

static bool IsCodeFile(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    static const wchar_t* codeExts[] = {
        L".py", L".ps1", L".js", L".ts", L".jsx", L".tsx",
        L".cpp", L".c", L".h", L".hpp", L".cs", L".vb",
        L".java", L".go", L".rs", L".rb", L".php", L".r",
        L".sh", L".bat", L".cmd", L".sql",
        L".json", L".xml", L".yaml", L".yml", L".toml", L".ini", L".cfg",
        L".html", L".css", L".scss", L".md", L".txt", L".log"
    };
    for (auto e : codeExts) if (ext == e) return true;
    return false;
}

void LaunchItem(Icon& icon) {
    // Get working directory
    wchar_t workingDir[MAX_PATH];
    wcscpy_s(workingDir, icon.path.c_str());
    PathRemoveFileSpecW(workingDir);

    // If custom open command is specified: Open CMD = exe + flags, Path = file to open
    if (!icon.openCommand.empty()) {
        std::wstring cmdLine = icon.openCommand;
        if (!icon.path.empty()) {
            cmdLine += L" \"" + icon.path + L"\"";
        }
        std::vector<wchar_t> cmd(cmdLine.begin(), cmdLine.end());
        cmd.push_back(0);
        STARTUPINFOW si = {}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        CreateProcessW(NULL, cmd.data(), NULL, NULL, FALSE, 0, NULL,
                       workingDir[0] ? workingDir : NULL, &si, &pi);
        if (pi.hProcess) CloseHandle(pi.hProcess);
        if (pi.hThread) CloseHandle(pi.hThread);
        if (icon.closeOnLaunch) PostQuitMessage(0);
        return;
    }

    // Get file extension to determine script type
    std::wstring ext;
    size_t dotPos = icon.path.find_last_of(L'.');
    if (dotPos != std::wstring::npos) {
        ext = icon.path.substr(dotPos);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    }

    // Handle PowerShell scripts (.ps1)
    if (ext == L".ps1") {
        std::wstring cmd = L"-ExecutionPolicy Bypass -NoProfile -File \"" + icon.path + L"\"";
        ShellExecuteW(NULL, L"open", L"powershell.exe", cmd.c_str(), workingDir, SW_SHOWNORMAL);
    }
    // Handle Python scripts (.py) - use configured path, or auto-detect
    else if (ext == L".py") {
        wchar_t pyPath[MAX_PATH];
        std::wstring pyExe;
        std::wstring pyArgs;
        if (!g_pythonPath.empty()) {
            pyExe = g_pythonPath;
            pyArgs = L"\"" + icon.path + L"\"";
        } else {
            bool hasPyLauncher = (SearchPathW(NULL, L"py.exe", NULL, MAX_PATH, pyPath, NULL) > 0);
            if (hasPyLauncher) {
                pyExe = L"py.exe";
                pyArgs = L"-3 \"" + icon.path + L"\"";
            } else {
                bool hasPython3 = (SearchPathW(NULL, L"python3.exe", NULL, MAX_PATH, pyPath, NULL) > 0);
                pyExe = hasPython3 ? L"python3.exe" : L"python.exe";
                pyArgs = L"\"" + icon.path + L"\"";
            }
        }
        if (icon.showTerminal) {
            // -X utf8 + chcp 65001 ensures Norwegian/special chars display correctly
            std::wstring cmd = L"/k chcp 65001 >nul && \"" + pyExe + L"\" -X utf8 " + pyArgs;
            ShellExecuteW(NULL, L"open", L"cmd.exe", cmd.c_str(), workingDir, SW_SHOWNORMAL);
        } else {
            // Launch silently, capture stdout+stderr, report errors
            // -X utf8: force Python to emit UTF-8 so Norwegian chars survive the pipe
            std::wstring cmdLine = L"\"" + pyExe + L"\" -X utf8 " + pyArgs;
            std::wstring scriptPath = icon.path;
            std::wstring wd = workingDir;
            std::thread([cmdLine, pyExe, scriptPath, wd]() {
                HANDLE hRead, hWrite;
                SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
                if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return;
                SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
                STARTUPINFOW si = {};
                si.cb = sizeof(si); si.hStdOutput = hWrite; si.hStdError = hWrite;
                si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION pi = {};
                std::wstring cmd = cmdLine;
                bool ok = CreateProcessW(NULL, &cmd[0], NULL, NULL, TRUE,
                    CREATE_NO_WINDOW, NULL, wd.empty() ? NULL : wd.c_str(), &si, &pi);
                CloseHandle(hWrite);
                if (!ok) { CloseHandle(hRead); return; }
                std::string output;
                char buf[4096]; DWORD n = 0;
                while (ReadFile(hRead, buf, sizeof(buf), &n, NULL) && n > 0)
                    output.append(buf, n);
                CloseHandle(hRead);
                WaitForSingleObject(pi.hProcess, INFINITE);
                DWORD exitCode = 0;
                GetExitCodeProcess(pi.hProcess, &exitCode);
                CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
                // Trigger on non-zero exit, or on zero exit with empty output (script
                // caught its own errors and showed its own dialog without printing to stderr)
                bool scriptFailed = (exitCode != 0) || output.empty();
                if (scriptFailed && g_mainHwnd) {
                    std::wstring version = GetPythonVersion(pyExe);
                    auto missing = ExtractMissingPackages(output);
                    bool hasReq = false;
                    if (missing.empty()) {
                        // Script handled errors itself — check for requirements.txt
                        auto reqPkgs = ParseRequirementsTxt(wd);
                        if (!reqPkgs.empty()) {
                            missing = reqPkgs;
                            hasReq = true;
                        }
                    }
                    // Only post if there's something to show
                    if (!output.empty() || !missing.empty()) {
                        std::wstring woutput = stringToWstring(output);
                        auto* info = new PyErrorInfo{ woutput, version, scriptPath, pyExe, missing, hasReq };
                        if (!PostMessageW(g_mainHwnd, WM_PYTHON_ERROR, 0, (LPARAM)info))
                            delete info;
                    }
                }
            }).detach();
        }
    }
    // Handle batch scripts (.bat, .cmd)
    else if (ext == L".bat" || ext == L".cmd") {
        std::wstring cmd = L"/k chcp 65001 >nul && \"" + icon.path + L"\"";
        ShellExecuteW(NULL, L"open", L"cmd.exe", cmd.c_str(), workingDir, SW_SHOWNORMAL);
    }
    // Handle regular executables or show terminal mode
    else if (icon.showTerminal) {
        std::wstring cmd = L"/k chcp 65001 >nul && \"" + icon.path + L"\"";
        ShellExecuteW(NULL, L"open", L"cmd.exe", cmd.c_str(), workingDir, SW_SHOWNORMAL);
    }
    // Default: Open normally
    else {
        ShellExecuteW(NULL, L"open", icon.path.c_str(), NULL, workingDir, SW_SHOWNORMAL);
    }

    if (icon.closeOnLaunch) PostQuitMessage(0);
}

// --- Direct2D resource management ---
void CreateD2DResources(HWND hwnd) {
    if (g_renderTarget) return;
    RECT rc; GetClientRect(hwnd, &rc);
    g_d2dFactory->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(rc.right, rc.bottom), D2D1_PRESENT_OPTIONS_IMMEDIATELY),
        &g_renderTarget);
    if (g_renderTarget) {
        g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &g_d2dBrush);
    }
}

void DiscardD2DResources() {
    // Release device-dependent resources
    for (auto& tab : g_tabs)
        for (auto& icon : tab.icons)
            if (icon.d2dBitmap) { icon.d2dBitmap->Release(); icon.d2dBitmap = nullptr; }
    if (g_duplicateIconData.d2dBitmap) { g_duplicateIconData.d2dBitmap->Release(); g_duplicateIconData.d2dBitmap = nullptr; }
    if (g_d2dBrush) { g_d2dBrush->Release(); g_d2dBrush = nullptr; }
    if (g_renderTarget) { g_renderTarget->Release(); g_renderTarget = nullptr; }
}

void EnsureD2DBitmap(Icon& icon) {
    if (icon.d2dBitmap || !icon.cachedBitmap || !g_renderTarget) return;
    int w = icon.cachedBitmap->GetWidth(), h = icon.cachedBitmap->GetHeight();
    BitmapData bd;
    Rect lockRect(0, 0, w, h);
    if (icon.cachedBitmap->LockBits(&lockRect, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
        g_renderTarget->CreateBitmap(
            D2D1::SizeU(w, h), bd.Scan0, bd.Stride,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &icon.d2dBitmap);
        icon.cachedBitmap->UnlockBits(&bd);
    }
    // Free CPU-side bitmap after GPU upload - saves memory
    if (icon.d2dBitmap && icon.cachedBitmap) {
        delete icon.cachedBitmap;
        icon.cachedBitmap = nullptr;
    }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_ERASEBKGND:
        return 1; // Prevent flickering and default background painting

    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        // Load config asynchronously after window is shown for faster startup
        PostMessage(hwnd, WM_USER + 1, 0, 0);
        return 0;

    case WM_USER + 1:  // Async config load
        {
            LoadConfig();
            SetWindowPos(hwnd, NULL, (int)g_winX, (int)g_winY, (int)g_winW, (int)g_winH, SWP_NOZORDER);

            // Load only the visible tab first; other tabs are loaded when selected.
            LoadTabIconsAsync(hwnd, g_currentTabIndex);

            // Paint skeleton UI right away (icons appear as they load)
            InvalidateRect(hwnd, NULL, FALSE);
            UpdateWindow(hwnd);

            // Window icon from resource or file
            std::wstring iconPath = GetExePath() + L"\\icon.ico";
            HANDLE hIconRes = LoadImageW(GetModuleHandle(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
            if (hIconRes) {
                 SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIconRes);
                 SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIconRes);
            } else if (PathFileExistsW(iconPath.c_str())) {
                HANDLE hIcon = LoadImageW(NULL, iconPath.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE | LR_SHARED);
                if (hIcon) {
                    SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
                    SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
                }
            }
            return 0;
        }

    case WM_ICONS_LOADED:
        // Background thread finished - create D2D bitmaps and repaint
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_SETCURSOR:
        if (g_isDrawing) { SetCursor(LoadCursor(NULL, IDC_CROSS)); return TRUE; }
        return DefWindowProc(hwnd, uMsg, wParam, lParam);

    case WM_NCACTIVATE:
        // Prevent default frame from drawing on activation/deactivation
        return TRUE;

    case WM_NCCALCSIZE:
        // Remove standard frame (Caption/Border) but keep client area full size
        if (wParam == TRUE) return 0;
        return DefWindowProc(hwnd, uMsg, wParam, lParam);

    case WM_SIZE:
        if (g_renderTarget) {
            RECT rc; GetClientRect(hwnd, &rc);
            g_renderTarget->Resize(D2D1::SizeU(rc.right, rc.bottom));
        }
        return 0;

    case WM_NCHITTEST:
    {
        LRESULT hit = DefWindowProc(hwnd, uMsg, wParam, lParam);
        if (hit == HTCLIENT) {
            POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt); RECT rc; GetClientRect(hwnd, &rc);
            const int edge = 6;
            bool onLeft = pt.x < edge;
            bool onRight = pt.x > rc.right - edge;
            bool onTop = pt.y < edge;
            bool onBottom = pt.y > rc.bottom - edge;
            if (onTop && onLeft) return HTTOPLEFT;
            if (onTop && onRight) return HTTOPRIGHT;
            if (onBottom && onLeft) return HTBOTTOMLEFT;
            if (onBottom && onRight) return HTBOTTOMRIGHT;
            if (onLeft) return HTLEFT;
            if (onRight) return HTRIGHT;
            if (onTop) return HTTOP;
            if (onBottom) return HTBOTTOM;
            if (pt.x > rc.right - 40 && pt.y < 40) return HTCLIENT;
            if (pt.y < TITLE_BAR_HEIGHT) return HTCAPTION;
        }
        return hit;
    }

    case WM_TIMER:
        if (wParam == ID_KEYBOARD_PULSE_TIMER) {
            if (g_currentTabIndex >= g_tabs.size()) {
                KillTimer(hwnd, ID_KEYBOARD_PULSE_TIMER); g_physicsTimerActive = false; DisableHighResolutionTimer(); return 0;
            }
            auto& icons = g_tabs[g_currentTabIndex].icons;
            if (icons.empty()) {
                KillTimer(hwnd, ID_KEYBOARD_PULSE_TIMER); g_physicsTimerActive = false; DisableHighResolutionTimer(); return 0;
            }

            // Measure real elapsed time with high-precision counter
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            float frameDt = (float)(now.QuadPart - g_lastPhysTick.QuadPart) / (float)g_perfFreq.QuadPart;
            g_lastPhysTick = now;
            if (frameDt > PHYS_MAX_DT) frameDt = PHYS_MAX_DT;
            if (frameDt < 0.001f) return 0;  // Skip if too fast

            // Cached DPI (only update occasionally)
            if (g_cachedMaxGravPx == 0.0f) {
                HDC phdc = GetDC(hwnd);
                g_cachedDpi = (float)GetDeviceCaps(phdc, LOGPIXELSX);
                ReleaseDC(hwnd, phdc);
                g_cachedMaxGravPx = g_cachedDpi * 4.0f / 25.4f;
            }
            float maxGravPx = g_cachedMaxGravPx;
            float gravRange = 200.0f;

            // Phase 1: Store displacement history + compute delayed wave forces
            size_t n = icons.size();
            for (size_t i = 0; i < n; i++) {
                icons[i].waveHist[icons[i].waveHistIdx] = icons[i].physDisp;
                icons[i].waveHistIdx = (icons[i].waveHistIdx + 1) % Icon::WAVE_HIST_SIZE;
            }
            // Pre-compute wave forces once per frame (O(n²) but n is small)
            float waveForcesBuf[64] = {};  // Stack-allocated for up to 64 icons
            float* waveForces = (n <= 64) ? waveForcesBuf : new float[n]();
            if (n > 64) memset(waveForces, 0, n * sizeof(float));
            for (size_t i = 0; i < n; i++) {
                float cx_i = icons[i].x + icons[i].size / 2.0f;
                float cy_i = icons[i].y + icons[i].size / 2.0f;
                for (size_t j = 0; j < n; j++) {
                    if (i == j) continue;
                    float ddx = icons[j].x + icons[j].size/2.0f - cx_i;
                    float ddy = icons[j].y + icons[j].size/2.0f - cy_i;
                    float dist = sqrtf(ddx*ddx + ddy*ddy);
                    if (dist < 0.1f) continue;
                    int delayTicks = (int)(dist / (PHYS_WAVE_SPEED * 0.008f));  // Based on 8ms tick
                    if (delayTicks >= Icon::WAVE_HIST_SIZE) continue;
                    int hIdx = (icons[j].waveHistIdx - 1 - delayTicks + Icon::WAVE_HIST_SIZE * 2) % Icon::WAVE_HIST_SIZE;
                    float delayedDisp = icons[j].waveHist[hIdx];
                    if (fabsf(delayedDisp) < 0.0001f) continue;
                    float srcSizeRatio = icons[j].size / 64.0f;
                    float coupling = PHYS_WAVE_COUPLING * srcSizeRatio * srcSizeRatio * expf(-dist / PHYS_WAVE_DECAY);
                    waveForces[i] += delayedDisp * coupling;
                }
            }

            // Phase 2: Sub-stepped physics for smooth, stable integration
            int numSteps = (int)(frameDt / PHYS_FIXED_DT) + 1;
            if (numSteps > 12) numSteps = 12;  // Safety cap
            float stepDt = frameDt / (float)numSteps;

            bool anyActive = false;
            for (size_t i = 0; i < n; i++) {
                auto& icon = icons[i];
                float sizeRatio = icon.size / 64.0f;
                float effectiveMass = sizeRatio * sizeRatio;
                if (effectiveMass < 0.25f) effectiveMass = 0.25f;

                // Sub-step spring-mass-damper for stability
                for (int step = 0; step < numSteps; step++) {
                    float springF = -PHYS_SPRING * icon.physDisp;
                    float dampF = -PHYS_DAMPING * sizeRatio * icon.physVel;
                    float totalF = springF + dampF + waveForces[i];
                    icon.physVel += (totalF / effectiveMass) * stepDt;
                    icon.physDisp += icon.physVel * stepDt;
                }
                // Hard clamp to prevent runaway oscillation from resonance
                if (icon.physDisp > 0.4f) icon.physDisp = 0.4f;
                else if (icon.physDisp < -0.4f) icon.physDisp = -0.4f;
                if (icon.physVel > 5.0f) icon.physVel = 5.0f;
                else if (icon.physVel < -5.0f) icon.physVel = -5.0f;

                // Gravity: magnetic attraction toward mouse (once per frame, not sub-stepped)
                float tgx = 0.0f, tgy = 0.0f;
                float cx = icon.x + icon.size / 2.0f;
                float cy = icon.y + icon.size / 2.0f;
                bool mouseOver = g_mouseInClient &&
                    (g_mouseX >= icon.x && g_mouseX <= icon.x + icon.size &&
                     g_mouseY >= icon.y && g_mouseY <= icon.y + icon.size);
                if (mouseOver) {
                    float dx = g_mouseX - cx, dy = g_mouseY - cy;
                    tgx = dx * 0.6f; tgy = dy * 0.6f;
                    float mag = sqrtf(tgx*tgx + tgy*tgy);
                    if (mag > maxGravPx) { tgx *= maxGravPx / mag; tgy *= maxGravPx / mag; }
                    float sf = 3.0f * frameDt;
                    if (sf > 1.0f) sf = 1.0f;
                    icon.gravOffX += (tgx - icon.gravOffX) * sf;
                    icon.gravOffY += (tgy - icon.gravOffY) * sf;
                } else if (g_mouseInClient) {
                    float dx = g_mouseX - cx, dy = g_mouseY - cy;
                    float dist = sqrtf(dx*dx + dy*dy);
                    bool clamped = false;
                    if (dist > 0.1f && dist < gravRange) {
                        float edgeDist = dist - icon.size / 2.0f;
                        if (edgeDist < 0.5f) edgeDist = 0.5f;
                        float refDist = 20.0f;
                        float str = (refDist * refDist) / (edgeDist * edgeDist) * expf(-edgeDist / 50.0f);
                        tgx = (dx / dist) * maxGravPx * str;
                        tgy = (dy / dist) * maxGravPx * str;
                        float mag = sqrtf(tgx*tgx + tgy*tgy);
                        if (mag > maxGravPx) {
                            tgx *= maxGravPx / mag; tgy *= maxGravPx / mag;
                            clamped = true;
                        }
                    }
                    if (clamped) {
                        icon.gravOffX = tgx; icon.gravOffY = tgy;
                    } else {
                        float forceMag = sqrtf(tgx*tgx + tgy*tgy);
                        float gravStr = forceMag / (maxGravPx + 0.001f);
                        float sf = (PHYS_GRAV_SMOOTH + 60.0f * gravStr) * frameDt;
                        if (sf > 1.0f) sf = 1.0f;
                        icon.gravOffX += (tgx - icon.gravOffX) * sf;
                        icon.gravOffY += (tgy - icon.gravOffY) * sf;
                    }
                } else {
                    float sf = PHYS_GRAV_SMOOTH * frameDt;
                    if (sf > 1.0f) sf = 1.0f;
                    icon.gravOffX += (0.0f - icon.gravOffX) * sf;
                    icon.gravOffY += (0.0f - icon.gravOffY) * sf;
                }
                if (!mouseOver && fabsf(icon.gravOffX) < 0.05f && fabsf(tgx) < 0.01f) icon.gravOffX = 0.0f;
                if (!mouseOver && fabsf(icon.gravOffY) < 0.05f && fabsf(tgy) < 0.01f) icon.gravOffY = 0.0f;

                if (fabsf(icon.physDisp) > 0.0005f || fabsf(icon.physVel) > 0.001f) anyActive = true;
                if (fabsf(icon.gravOffX) > 0.05f || fabsf(icon.gravOffY) > 0.05f) anyActive = true;
            }
            if (n > 64) delete[] waveForces;

            // Deselect after timeout if physics at rest
            if (g_selectedIconIndex >= 0) {
                DWORD elapsed = GetTickCount() - g_lastKeyboardActivity;
                if (elapsed > KEYBOARD_SELECTION_TIMEOUT) {
                    auto& sel = icons[g_selectedIconIndex];
                    if (fabsf(sel.physDisp) < 0.001f && fabsf(sel.physVel) < 0.001f) {
                        g_selectedIconIndex = -1;
                    }
                }
            }

            // Stop timer when everything is at rest
            if (!anyActive && !g_mouseInClient) {
                for (auto& icon : icons) {
                    icon.physDisp = 0; icon.physVel = 0;
                    icon.gravOffX = 0; icon.gravOffY = 0;
                }
                KillTimer(hwnd, ID_KEYBOARD_PULSE_TIMER);
                g_physicsTimerActive = false;
                DisableHighResolutionTimer();
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps; BeginPaint(hwnd, &ps);
        CreateD2DResources(hwnd);
        if (!g_renderTarget) { EndPaint(hwnd, &ps); return 0; }
        RECT rc; GetClientRect(hwnd, &rc);
        auto* rt = g_renderTarget;
        auto* br = g_d2dBrush;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(30/255.f, 30/255.f, 30/255.f));

        // Title Bar
        br->SetColor(D2D1::ColorF(20/255.f, 20/255.f, 20/255.f));
        rt->FillRectangle(D2D1::RectF(-1.f, -1.f, (float)rc.right+2, (float)TITLE_BAR_HEIGHT+1), br);
        br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        rt->DrawText(L"MenyApp", 7, g_fmtTitle, D2D1::RectF(15, 8, 300, 40), br);

        // Close button
        br->SetColor(D2D1::ColorF(150/255.f, 40/255.f, 40/255.f));
        D2D1_RECT_F closeR = D2D1::RectF((float)rc.right-40, 5, (float)rc.right-10, 35);
        rt->FillRectangle(closeR, br);
        br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        rt->DrawText(L"X", 1, g_fmtTab, closeR, br);

        // Tabs
        float tabX = 0; float tabW = 100; float tabY = (float)TITLE_BAR_HEIGHT;
        for (size_t i = 0; i < g_tabs.size(); i++) {
            D2D1_RECT_F tr = D2D1::RectF(tabX, tabY, tabX+tabW, tabY+(float)TAB_HEIGHT);
            br->SetColor(D2D1::ColorF((i==g_currentTabIndex ? 60:40)/255.f, (i==g_currentTabIndex ? 60:40)/255.f, (i==g_currentTabIndex ? 60:40)/255.f));
            rt->FillRectangle(tr, br);
            br->SetColor(D2D1::ColorF(80/255.f, 80/255.f, 80/255.f));
            rt->DrawRectangle(tr, br);
            br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
            rt->DrawText(g_tabs[i].name.c_str(), (UINT32)g_tabs[i].name.size(), g_fmtTab, tr, br);
            tabX += tabW;
        }

        if (g_currentTabIndex < g_tabs.size()) {
            Tab& tab = g_tabs[g_currentTabIndex];

            // Grid cells (dashed)
            for (const auto& cell : tab.gridCells) {
                br->SetColor(D2D1::ColorF(85/255.f, 85/255.f, 85/255.f));
                rt->DrawRectangle(D2D1::RectF(cell.x, cell.y, cell.x+cell.width, cell.y+cell.height), br, 2.0f, g_dashStroke);
                if (!cell.description.empty()) {
                    br->SetColor(D2D1::ColorF(136/255.f, 136/255.f, 136/255.f));
                    D2D1_RECT_F tr2 = D2D1::RectF(cell.x+5, cell.y+cell.height-20, cell.x+cell.width, cell.y+cell.height);
                    rt->DrawText(cell.description.c_str(), (UINT32)cell.description.size(), g_fmtItalic, tr2, br);
                }
            }

            // Icons
            for (size_t i = 0; i < tab.icons.size(); i++) {
                auto& icon = tab.icons[i];
                // Skip if still loading on background thread
                if (icon.loadState.load() < 2 && !icon.cachedBitmap) {
                    // Draw placeholder and continue
                    float bs = (float)icon.size;
                    br->SetColor(D2D1::ColorF(40/255.f, 40/255.f, 40/255.f, 0.5f));
                    rt->FillRectangle(D2D1::RectF(icon.x, icon.y, icon.x+bs, icon.y+bs), br);
                    if (!icon.description.empty()) {
                        br->SetColor(D2D1::ColorF(D2D1::ColorF::White, 0.5f));
                        float dx = icon.x + bs/2 - bs/2 - 20;
                        rt->DrawText(icon.description.c_str(), (UINT32)icon.description.size(), g_fmtReg,
                            D2D1::RectF(dx, icon.y+bs+5, dx+bs+40, icon.y+bs+45), br);
                    }
                    continue;
                }
                EnsureD2DBitmap(icon);

                float baseSize = (float)icon.size;
                float centerX = icon.x + baseSize / 2.0f;
                float centerY = icon.y + baseSize / 2.0f;
                float drawCenterX = centerX + icon.gravOffX;
                float drawCenterY = centerY + icon.gravOffY;
                float scale = 1.0f + icon.physDisp;

                bool needsTransform = (scale != 1.0f) || (icon.gravOffX != 0.0f) || (icon.gravOffY != 0.0f);
                if (needsTransform) {
                    rt->SetTransform(
                        D2D1::Matrix3x2F::Translation(-drawCenterX, -drawCenterY) *
                        D2D1::Matrix3x2F::Scale(scale, scale) *
                        D2D1::Matrix3x2F::Translation(drawCenterX, drawCenterY));
                }

                if (icon.d2dBitmap) {
                    auto bsz = icon.d2dBitmap->GetSize();
                    float dx = drawCenterX - bsz.width/2.0f, dy = drawCenterY - bsz.height/2.0f;
                    rt->DrawBitmap(icon.d2dBitmap, D2D1::RectF(dx, dy, dx+bsz.width, dy+bsz.height));
                } else {
                    float rx = drawCenterX - baseSize/2.0f, ry = drawCenterY - baseSize/2.0f;
                    br->SetColor(D2D1::ColorF(40/255.f, 40/255.f, 40/255.f));
                    rt->FillRectangle(D2D1::RectF(rx, ry, rx+baseSize, ry+baseSize), br);
                    br->SetColor(D2D1::ColorF(80/255.f, 80/255.f, 80/255.f));
                    rt->DrawRectangle(D2D1::RectF(rx, ry, rx+baseSize, ry+baseSize), br);
                }

                if (needsTransform) rt->SetTransform(D2D1::Matrix3x2F::Identity());

                // Text stays at original position
                if (!icon.description.empty()) {
                    br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
                    float descX = centerX - baseSize/2.0f - 20.0f;
                    float descY = centerY + baseSize/2.0f + 5.0f;
                    rt->DrawText(icon.description.c_str(), (UINT32)icon.description.size(), g_fmtReg,
                        D2D1::RectF(descX, descY, descX+baseSize+40, descY+40), br);
                }
            }

            // DEBUG segments
            if (g_showDebugSegments && g_selectedIconIndex >= 0 && g_selectedIconIndex < (int)tab.icons.size()) {
                const Icon& si = tab.icons[g_selectedIconIndex];
                float cx = si.x + si.size/2.0f, cy = si.y + si.size/2.0f;
                const float PI = 3.14159265f;
                struct { float a; float r,g,b,al; const wchar_t* l; } segs[] = {
                    {0, 1,0,0, 80/255.f, L"RIGHT"}, {PI/2, 0,1,0, 80/255.f, L"DOWN"},
                    {PI, 0,0,1, 80/255.f, L"LEFT"}, {3*PI/2, 1,1,0, 80/255.f, L"UP"}
                };
                for (int s=0;s<4;s++) {
                    float sa=segs[s].a-PI/4, ea=segs[s].a+PI/4;
                    br->SetColor(D2D1::ColorF(segs[s].r,segs[s].g,segs[s].b,segs[s].al));
                    for (int rv=50;rv<=250;rv+=50) {
                        rt->DrawLine(D2D1::Point2F(cx,cy), D2D1::Point2F(cx+rv*cosf(sa),cy+rv*sinf(sa)), br, 2.0f);
                        rt->DrawLine(D2D1::Point2F(cx,cy), D2D1::Point2F(cx+rv*cosf(ea),cy+rv*sinf(ea)), br, 2.0f);
                    }
                    float lx=cx+150*cosf(segs[s].a)-30, ly=cy+150*sinf(segs[s].a)-10;
                    rt->DrawText(segs[s].l, (UINT32)wcslen(segs[s].l), g_fmtReg, D2D1::RectF(lx,ly,lx+60,ly+20), br);
                }
                for (size_t i=0;i<tab.icons.size();i++) {
                    if ((int)i==g_selectedIconIndex) continue;
                    float tcx=tab.icons[i].x+tab.icons[i].size/2.f, tcy=tab.icons[i].y+tab.icons[i].size/2.f;
                    float ddx=tcx-cx, ddy=tcy-cy, dist=sqrtf(ddx*ddx+ddy*ddy);
                    float angle=atan2f(ddy,ddx); if(angle<0)angle+=2*PI;
                    for (int s=0;s<4;s++) {
                        float ad=fabsf(angle-segs[s].a); if(ad>PI)ad=2*PI-ad;
                        if (ad<=PI/2) {
                            br->SetColor(D2D1::ColorF(segs[s].r,segs[s].g,segs[s].b,segs[s].al));
                            rt->DrawLine(D2D1::Point2F(cx,cy), D2D1::Point2F(tcx,tcy), br, 1.0f);
                            wchar_t st[50]; swprintf_s(st,L"%.0f",dist*powf(10,ad/(PI/2)));
                            br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
                            rt->DrawText(st,(UINT32)wcslen(st),g_fmtReg,D2D1::RectF(tcx-30,tcy-10,tcx+30,tcy+10),br);
                            break;
                        }
                    }
                }
            }

            if (g_isDrawing) {
                br->SetColor(D2D1::ColorF(0, 1.0f, 0));
                float x=std::min(g_drawStartX,g_drawCurrX), y=std::min(g_drawStartY,g_drawCurrY);
                float w=fabsf(g_drawCurrX-g_drawStartX), h=fabsf(g_drawCurrY-g_drawStartY);
                rt->DrawRectangle(D2D1::RectF(x,y,x+w,y+h), br, 2.0f);
            }

            // Dragged icon from different tab
            if (g_dragMode == DRAG_ICON && g_dragSourceTab != -1 && g_dragSourceTab != (int)g_currentTabIndex) {
                if (g_dragSourceTab < (int)g_tabs.size() && g_dragIndex >= 0 && g_dragIndex < (int)g_tabs[g_dragSourceTab].icons.size()) {
                    auto& icon = g_tabs[g_dragSourceTab].icons[g_dragIndex];
                    EnsureD2DBitmap(icon);
                    float bs=(float)icon.size, cxd=icon.x+bs/2, cyd=icon.y+bs/2;
                    if (icon.d2dBitmap) {
                        auto bsz=icon.d2dBitmap->GetSize();
                        float dx=cxd-bsz.width/2, dy=cyd-bsz.height/2;
                        rt->DrawBitmap(icon.d2dBitmap, D2D1::RectF(dx,dy,dx+bsz.width,dy+bsz.height));
                    } else {
                        br->SetColor(D2D1::ColorF(60/255.f,60/255.f,60/255.f));
                        rt->FillRectangle(D2D1::RectF(icon.x,icon.y,icon.x+bs,icon.y+bs), br);
                        br->SetColor(D2D1::ColorF(80/255.f,80/255.f,80/255.f));
                        rt->DrawRectangle(D2D1::RectF(icon.x,icon.y,icon.x+bs,icon.y+bs), br);
                    }
                    if (!icon.description.empty()) {
                        br->SetColor(D2D1::ColorF(D2D1::ColorF::White));
                        rt->DrawText(icon.description.c_str(),(UINT32)icon.description.size(),g_fmtReg,
                            D2D1::RectF(icon.x-20,icon.y+bs+5,icon.x+bs+20,icon.y+bs+45), br);
                    }
                }
            }
        }

        // Floating duplicate icon being placed
        if (g_placingDuplicate) {
            auto& icon = g_duplicateIconData;
            EnsureD2DBitmap(icon);
            float bs = (float)icon.size;
            float cx = icon.x + bs / 2.0f, cy = icon.y + bs / 2.0f;
            if (icon.d2dBitmap) {
                auto bsz = icon.d2dBitmap->GetSize();
                float dx = cx - bsz.width / 2.0f, dy = cy - bsz.height / 2.0f;
                rt->DrawBitmap(icon.d2dBitmap, D2D1::RectF(dx, dy, dx + bsz.width, dy + bsz.height), 0.6f);
            } else {
                br->SetColor(D2D1::ColorF(60/255.f, 60/255.f, 60/255.f, 0.6f));
                rt->FillRectangle(D2D1::RectF(icon.x, icon.y, icon.x + bs, icon.y + bs), br);
            }
            if (!icon.description.empty()) {
                br->SetColor(D2D1::ColorF(D2D1::ColorF::White, 0.6f));
                rt->DrawText(icon.description.c_str(), (UINT32)icon.description.size(), g_fmtReg,
                    D2D1::RectF(cx - bs/2.0f - 20.0f, cy + bs/2.0f + 5.0f, cx + bs/2.0f + 20.0f, cy + bs/2.0f + 45.0f), br);
            }
        }

        HRESULT hr = rt->EndDraw();
        if (SUCCEEDED(hr) && g_windowShown && !g_windowOpaque) {
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            g_windowOpaque = true;
        } else if (hr == D2DERR_RECREATE_TARGET) {
            DiscardD2DResources();
        }
        EndPaint(hwnd, &ps);
    }
    return 0;

    case WM_DROPFILES:
         {
            HDROP hDrop = (HDROP)wParam; POINT pt; DragQueryPoint(hDrop, &pt);
            int count = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
            for (int i = 0; i < count; i++) {
                wchar_t path[MAX_PATH]; DragQueryFileW(hDrop, i, path, MAX_PATH);
                if (g_tabs.empty()) g_tabs.push_back({L"Fane 1"});

                std::wstring droppedPath = path;
                std::wstring iconPath = path;
                std::wstring iconName;

                // Extract filename from dropped file (for .lnk files, use .lnk filename)
                size_t lastSlash = droppedPath.find_last_of(L"\\/");
                if (lastSlash != std::wstring::npos) {
                    std::wstring fileName = droppedPath.substr(lastSlash + 1);
                    // Remove extension
                    size_t lastDot = fileName.find_last_of(L".");
                    if (lastDot != std::wstring::npos) {
                        iconName = fileName.substr(0, lastDot);
                    } else {
                        iconName = fileName;
                    }
                }

                // If it's a .lnk file, resolve to target
                std::wstring ext = iconPath.substr(iconPath.find_last_of(L".") + 1);
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == L"lnk") {
                    std::wstring resolved = ResolveLnkTarget(iconPath);
                    if (!resolved.empty() && PathFileExistsW(resolved.c_str())) {
                        iconPath = resolved; // Use target instead of .lnk file
                    }
                }

                Icon newIcon; newIcon.path = iconPath; newIcon.description = iconName; newIcon.x = (float)pt.x; newIcon.y = (float)pt.y + (i * 80); newIcon.size = 64;
                newIcon.closeOnLaunch = false; newIcon.showTerminal = false; LoadImageForIcon(newIcon); newIcon.loadState.store(2);
                g_tabs[g_currentTabIndex].icons.push_back(newIcon);
            }
            DragFinish(hDrop); SaveConfig(); InvalidateRect(hwnd, NULL, FALSE);
         }
         return 0;

    case WM_LBUTTONDOWN:
    {
        float mx = (float)(short)LOWORD(lParam); float my = (float)(short)HIWORD(lParam);
        if (g_placingDuplicate) {
            if (g_currentTabIndex < g_tabs.size()) {
                Icon newIcon = g_duplicateIconData;
                newIcon.physDisp = 0; newIcon.physVel = 0;
                newIcon.gravOffX = 0; newIcon.gravOffY = 0;
                memset(newIcon.waveHist, 0, sizeof(newIcon.waveHist));
                newIcon.waveHistIdx = 0;
                newIcon.animCache = std::make_shared<IconAnimCache>();
                // Give the placed icon independent resources
                newIcon.d2dBitmap = nullptr;
                newIcon.cachedBitmap = nullptr;
                newIcon.sourceImage = nullptr;
                newIcon.loadState.store(0);
                LoadImageForIcon(newIcon);
                g_tabs[g_currentTabIndex].icons.push_back(newIcon);
                SaveConfig();
            }
            // Release duplicate's resources
            if (g_duplicateIconData.d2dBitmap) { g_duplicateIconData.d2dBitmap->Release(); g_duplicateIconData.d2dBitmap = nullptr; }
            g_duplicateIconData.cachedBitmap = nullptr;
            g_duplicateIconData.sourceImage = nullptr;
            g_placingDuplicate = false;
            SetCursor(LoadCursor(NULL, IDC_ARROW));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (g_isDrawing) { g_drawStartX = mx; g_drawStartY = my; g_drawCurrX = mx; g_drawCurrY = my; SetCapture(hwnd); return 0; }
        RECT rc; GetClientRect(hwnd, &rc); if (mx > rc.right - 40 && my < 40) { PostQuitMessage(0); return 0; }
        if (my > TITLE_BAR_HEIGHT && my < TITLE_BAR_HEIGHT + TAB_HEIGHT) {
            int clickedTab = (int)(mx / 100);
            if (clickedTab >= 0 && clickedTab < g_tabs.size()) {
                g_currentTabIndex = clickedTab;
                LoadTabIconsAsync(hwnd, g_currentTabIndex);
                g_selectedIconIndex = -1; // Reset selection on tab change
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        if (g_currentTabIndex >= g_tabs.size()) return 0;
        
        auto& icons = g_tabs[g_currentTabIndex].icons;
        for (int i = (int)icons.size() - 1; i >= 0; i--) {
            float s = (float)icons[i].size;
            if (mx >= icons[i].x && mx <= icons[i].x + s && my >= icons[i].y && my <= icons[i].y + s) {
                // Physics impulse: push icon down into "water" (scaled by mass)
                // Resonance: adds to existing velocity (click in phase = amplify, anti-phase = dampen)
                { float mr = icons[i].size / 64.0f; icons[i].physVel += PHYS_CLICK_IMPULSE / (mr * mr); }
                g_selectedIconIndex = i;
                g_lastKeyboardActivity = GetTickCount();
                StartPhysicsTimer(hwnd);

                g_clickX = mx; g_clickY = my;
                g_dragSourceTab = g_currentTabIndex;

                return 0;
            }
        }
        auto& grids = g_tabs[g_currentTabIndex].gridCells;
        for (int i = (int)grids.size() - 1; i >= 0; i--) {
             if (HitTestFrame(grids[i], mx, my)) {
                 g_dragIndex = i;
                 g_offX = mx - grids[i].x;
                 g_offY = my - grids[i].y;
                 g_dragMode = DRAG_GRID;
                 SetCapture(hwnd);
                 return 0;
             }
        }
    }
    return 0;
    
    // NEW RBUTTON LOGIC: Animation trigger for Right Click
    case WM_RBUTTONDOWN:
    {
        float mx = (float)(short)LOWORD(lParam); float my = (float)(short)HIWORD(lParam);

        // Check if right-click is on tab bar
        if (my > TITLE_BAR_HEIGHT && my < TITLE_BAR_HEIGHT + TAB_HEIGHT) {
            int clickedTab = (int)(mx / 100);
            if (clickedTab >= 0 && clickedTab < g_tabs.size()) {
                g_rightClickedTab = clickedTab;
                return 0;
            }
        }

        if (g_currentTabIndex >= g_tabs.size()) return 0;
        auto& icons = g_tabs[g_currentTabIndex].icons;
        for (int i = (int)icons.size() - 1; i >= 0; i--) {
            float s = (float)icons[i].size;
            if (mx >= icons[i].x && mx <= icons[i].x + s && my >= icons[i].y && my <= icons[i].y + s) {
                // Physics impulse for right-click (scaled by mass)
                { float mr = icons[i].size / 64.0f; icons[i].physVel += PHYS_CLICK_IMPULSE / (mr * mr); }
                g_selectedIconIndex = i;
                g_lastKeyboardActivity = GetTickCount();
                StartPhysicsTimer(hwnd);
            }
        }
    }
    return 0;

    case WM_LBUTTONUP:
        if (g_isDrawing) {
            g_isDrawing = false; ReleaseCapture(); SetCursor(LoadCursor(NULL, IDC_ARROW));
            if (g_currentTabIndex < g_tabs.size()) {
                float x = std::min(g_drawStartX, g_drawCurrX); float y = std::min(g_drawStartY, g_drawCurrY); float w = abs(g_drawCurrX - g_drawStartX); float h = abs(g_drawCurrY - g_drawStartY);
                if (w > 10 && h > 10) { GridCell cell; cell.x = x; cell.y = y; cell.width = w; cell.height = h; cell.description = L"New Group"; g_tabs[g_currentTabIndex].gridCells.push_back(cell); SaveConfig(); }
            }
             InvalidateRect(hwnd, NULL, FALSE); return 0;
        }

        // Reset drag state
        if (g_dragMode != DRAG_NONE) {
            // If dragging an icon and we're on a different tab, move it
            if (g_dragMode == DRAG_ICON && g_dragSourceTab != -1 && g_dragSourceTab != g_currentTabIndex) {
                if (g_dragSourceTab < g_tabs.size() && g_currentTabIndex < g_tabs.size() && g_dragIndex < g_tabs[g_dragSourceTab].icons.size()) {
                    // Copy icon to new tab
                    Icon movedIcon = g_tabs[g_dragSourceTab].icons[g_dragIndex];
                    g_tabs[g_currentTabIndex].icons.push_back(movedIcon);

                    // Remove from old tab
                    g_tabs[g_dragSourceTab].icons.erase(g_tabs[g_dragSourceTab].icons.begin() + g_dragIndex);
                }
            }

            g_dragMode = DRAG_NONE;
            g_dragIndex = -1;
            g_dragSourceTab = -1;
            g_hoverTab = -1;
            g_hoverStartTime = 0;
            ReleaseCapture();
            SaveConfig();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_MOUSEMOVE:
    {
        float mx = (float)(short)LOWORD(lParam); float my = (float)(short)HIWORD(lParam);

        // Track mouse for gravity effect
        g_mouseX = mx; g_mouseY = my;
        if (!g_mouseInClient) {
            TRACKMOUSEEVENT tme = { sizeof(TRACKMOUSEEVENT) };
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            g_mouseInClient = true;
        }
        // Start physics timer for gravity smoothing
        StartPhysicsTimer(hwnd);

        if (g_placingDuplicate) {
            float s = (float)g_duplicateIconData.size;
            g_duplicateIconData.x = mx - s / 2.0f;
            g_duplicateIconData.y = my - s / 2.0f;
            SetCursor(LoadCursor(NULL, IDC_SIZEALL));
            InvalidateRect(hwnd, NULL, FALSE);
        }

        if (g_isDrawing && (wParam & MK_LBUTTON)) { g_drawCurrX = mx; g_drawCurrY = my; InvalidateRect(hwnd, NULL, FALSE); return 0; }

        // If holding down but not yet in Drag Mode, check distance
        if (g_selectedIconIndex != -1 && g_dragMode == DRAG_NONE && (wParam & MK_LBUTTON)) {
             float dx = mx - g_clickX; float dy = my - g_clickY;
             if (sqrtf(dx*dx + dy*dy) > 5.0f) {
                 // Trigger Drag
                 g_dragIndex = g_selectedIconIndex;
                 g_offX = mx - g_tabs[g_currentTabIndex].icons[g_dragIndex].x;
                 g_offY = my - g_tabs[g_currentTabIndex].icons[g_dragIndex].y;
                 g_dragMode = DRAG_ICON;
             }
        }

        if (g_dragMode != DRAG_NONE && g_dragIndex != -1) {
             if (g_dragMode == DRAG_ICON) {
                // Always update icon position on the SOURCE tab (where it was picked up)
                if (g_dragSourceTab >= 0 && g_dragSourceTab < g_tabs.size() && g_dragIndex < g_tabs[g_dragSourceTab].icons.size()) {
                    auto& icon = g_tabs[g_dragSourceTab].icons[g_dragIndex];
                    icon.x = mx - g_offX;
                    icon.y = my - g_offY;
                }

                // Check if hovering over tab bar
                if (my > TITLE_BAR_HEIGHT && my < TITLE_BAR_HEIGHT + TAB_HEIGHT) {
                    int hoverTab = (int)(mx / 100);
                    if (hoverTab >= 0 && hoverTab < g_tabs.size() && hoverTab != g_currentTabIndex) {
                        if (g_hoverTab != hoverTab) {
                            g_hoverTab = hoverTab;
                            g_hoverStartTime = GetTickCount();
                        } else {
                            DWORD elapsed = GetTickCount() - g_hoverStartTime;
                            if (elapsed >= TAB_SWITCH_DELAY) {
                                g_currentTabIndex = hoverTab;
                                LoadTabIconsAsync(hwnd, g_currentTabIndex);
                                g_hoverTab = -1;
                                g_hoverStartTime = 0;
                            }
                        }
                    } else {
                        g_hoverTab = -1;
                        g_hoverStartTime = 0;
                    }
                } else {
                    g_hoverTab = -1;
                    g_hoverStartTime = 0;
                }
            }
            else if (g_dragMode == DRAG_GRID) {
                if (g_currentTabIndex < g_tabs.size() && g_dragIndex < g_tabs[g_currentTabIndex].gridCells.size()) {
                    auto& cell = g_tabs[g_currentTabIndex].gridCells[g_dragIndex];
                    cell.x = mx - g_offX;
                    cell.y = my - g_offY;
                }
            }
        }
        // Always invalidate for gravity effect + drag updates
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSELEAVE:
        g_mouseInClient = false;
        g_mouseX = -1000.0f; g_mouseY = -1000.0f;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_EXITSIZEMOVE:
    {
        RECT rc; GetWindowRect(hwnd, &rc); g_winX = (float)rc.left; g_winY = (float)rc.top; g_winW = (float)(rc.right - rc.left); g_winH = (float)(rc.bottom - rc.top); SaveConfig(); return 0;
    }

    case WM_RBUTTONUP:
    {
        float mx = (float)(short)LOWORD(lParam); float my = (float)(short)HIWORD(lParam);

        // Check if right-click is on tab bar
        if (g_rightClickedTab != -1) {
            POINT pt; GetCursorPos(&pt); HMENU hMenu = CreatePopupMenu();
            AppendMenuW(hMenu, MF_STRING, ID_MENU_EDIT_TAB, L"Rename Tab");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(hMenu, MF_STRING, ID_MENU_RELOAD, L"Reload Config");
            AppendMenuW(hMenu, MF_STRING, ID_MENU_EXIT, L"Exit");
            TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(hMenu);
            // Don't reset g_rightClickedTab here - it's needed in WM_COMMAND
            return 0;
        }

        int hitIcon = -1; int hitGrid = -1;
        if (g_currentTabIndex < g_tabs.size()) {
            auto& icons = g_tabs[g_currentTabIndex].icons;
            for (int i = (int)icons.size() - 1; i >= 0; i--) {
                float s = (float)icons[i].size; if (mx >= icons[i].x && mx <= icons[i].x + s && my >= icons[i].y && my <= icons[i].y + s) { hitIcon = i; break; }
            }
            if (hitIcon == -1) {
                auto& grids = g_tabs[g_currentTabIndex].gridCells; for (int i = (int)grids.size() - 1; i >= 0; i--) { if (HitTestFrame(grids[i], mx, my)) { hitGrid = i; break; } }
            }
        }
        POINT pt; GetCursorPos(&pt); HMENU hMenu = CreatePopupMenu();
        if (hitIcon != -1) {
            g_dragIndex = hitIcon;
            AppendMenuW(hMenu, MF_STRING, ID_MENU_EDIT, L"Edit Icon");
            AppendMenuW(hMenu, MF_STRING, ID_MENU_DUPLICATE, L"Dupliser");
            if (g_currentTabIndex < g_tabs.size() && IsCodeFile(g_tabs[g_currentTabIndex].icons[hitIcon].path))
                AppendMenuW(hMenu, MF_STRING, ID_MENU_OPEN_VSCODE, L"\xc5pne i VS Code");
            AppendMenuW(hMenu, MF_STRING, ID_MENU_DELETE, L"Delete Icon");
        }
        else if (hitGrid != -1) { g_dragIndex = hitGrid; AppendMenuW(hMenu, MF_STRING, ID_MENU_EDIT_GRID, L"Edit Group"); AppendMenuW(hMenu, MF_STRING, ID_MENU_DELETE_GRID, L"Delete Group"); }
        else { g_offX = mx; g_offY = my; AppendMenuW(hMenu, MF_STRING, ID_MENU_START_DRAW, L"Draw New Group"); AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL); AppendMenuW(hMenu, MF_STRING, ID_MENU_SETTINGS, L"Innstillinger"); }
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL); AppendMenuW(hMenu, MF_STRING, ID_MENU_RELOAD, L"Reload Config"); AppendMenuW(hMenu, MF_STRING, ID_MENU_EXIT, L"Exit");
        TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL); DestroyMenu(hMenu);
    }
    return 0;

    case WM_COMMAND:
        switch(LOWORD(wParam)) {
            case ID_MENU_RELOAD: LoadConfig(); LoadTabIconsAsync(hwnd, g_currentTabIndex); InvalidateRect(hwnd, NULL, FALSE); break;
            case ID_MENU_EXIT: PostQuitMessage(0); break;
            case ID_MENU_DELETE: if (g_currentTabIndex < g_tabs.size() && g_dragIndex != -1) { g_tabs[g_currentTabIndex].icons.erase(g_tabs[g_currentTabIndex].icons.begin() + g_dragIndex); g_dragIndex = -1; SaveConfig(); InvalidateRect(hwnd, NULL, FALSE); } break;
            case ID_MENU_EDIT: if (g_currentTabIndex < g_tabs.size() && g_dragIndex != -1) { Icon* pIcon = &g_tabs[g_currentTabIndex].icons[g_dragIndex]; EditIconDialog::Show(hwnd, pIcon); } break;
            case ID_MENU_OPEN_VSCODE:
                if (g_currentTabIndex < g_tabs.size() && g_dragIndex >= 0 && g_dragIndex < (int)g_tabs[g_currentTabIndex].icons.size()) {
                    const std::wstring& filePath = g_tabs[g_currentTabIndex].icons[g_dragIndex].path;
                    wchar_t folder[MAX_PATH]; wcscpy_s(folder, filePath.c_str()); PathRemoveFileSpecW(folder);
                    // code -n "folder" "file"  (new window, folder as workspace, file opened)
                    std::wstring args = L"/c code -n \"" + std::wstring(folder) + L"\" \"" + filePath + L"\"";
                    ShellExecuteW(NULL, L"open", L"cmd.exe", args.c_str(), NULL, SW_HIDE);
                }
                break;
            case ID_MENU_DUPLICATE:
                if (g_currentTabIndex < g_tabs.size() && g_dragIndex >= 0 && g_dragIndex < (int)g_tabs[g_currentTabIndex].icons.size()) {
                    // Release any resources from a previous duplicate operation
                    if (g_duplicateIconData.d2dBitmap) { g_duplicateIconData.d2dBitmap->Release(); g_duplicateIconData.d2dBitmap = nullptr; }
                    g_duplicateIconData.cachedBitmap = nullptr;
                    g_duplicateIconData.sourceImage = nullptr;

                    g_duplicateIconData = g_tabs[g_currentTabIndex].icons[g_dragIndex];
                    g_duplicateIconData.physDisp = 0; g_duplicateIconData.physVel = 0;
                    g_duplicateIconData.gravOffX = 0; g_duplicateIconData.gravOffY = 0;
                    memset(g_duplicateIconData.waveHist, 0, sizeof(g_duplicateIconData.waveHist));
                    g_duplicateIconData.waveHistIdx = 0;
                    g_duplicateIconData.animCache = std::make_shared<IconAnimCache>();
                    // Null out all shared resource pointers so the duplicate loads independently
                    g_duplicateIconData.d2dBitmap = nullptr;
                    g_duplicateIconData.cachedBitmap = nullptr;
                    g_duplicateIconData.sourceImage = nullptr;
                    g_duplicateIconData.loadState.store(0);
                    LoadImageForIcon(g_duplicateIconData);
                    g_placingDuplicate = true;
                    SetCursor(LoadCursor(NULL, IDC_SIZEALL));
                }
                break;
            case ID_MENU_DELETE_GRID: if (g_currentTabIndex < g_tabs.size() && g_dragIndex != -1) { g_tabs[g_currentTabIndex].gridCells.erase(g_tabs[g_currentTabIndex].gridCells.begin() + g_dragIndex); g_dragIndex = -1; SaveConfig(); InvalidateRect(hwnd, NULL, FALSE); } break;
            case ID_MENU_EDIT_GRID: if (g_currentTabIndex < g_tabs.size() && g_dragIndex != -1) { GridCell* pCell = &g_tabs[g_currentTabIndex].gridCells[g_dragIndex]; EditGridDialog::Show(hwnd, pCell); } break;
            case ID_MENU_EDIT_TAB: { static int tempTabIndex; tempTabIndex = g_rightClickedTab; if (tempTabIndex >= 0 && tempTabIndex < g_tabs.size()) { EditTabDialog::Show(hwnd, &tempTabIndex); } g_rightClickedTab = -1; } break;
            case ID_MENU_START_DRAW: g_isDrawing = true; SetCursor(LoadCursor(NULL, IDC_CROSS)); break;
            case ID_MENU_SETTINGS: SettingsDialog::Show(hwnd); break;
        }
        return 0;

    // LAUNCH LOGIC MOVED TO DOUBLE CLICK
    case WM_LBUTTONDBLCLK:
         {
            float mx = (float)(short)LOWORD(lParam); float my = (float)(short)HIWORD(lParam);
            if (g_currentTabIndex >= g_tabs.size()) return 0;
            auto& icons = g_tabs[g_currentTabIndex].icons;
            for (int i = (int)icons.size() - 1; i >= 0; i--) {
                float s = (float)icons[i].size;
                if (mx >= icons[i].x && mx <= icons[i].x + s && my >= icons[i].y && my <= icons[i].y + s) {
                    LaunchItem(icons[i]); return 0;
                }
            }
         }
         return 0;

    case WM_KEYDOWN:
        {
            // ESC: cancel duplicate placement, or quit
            if (wParam == VK_ESCAPE) {
                if (g_placingDuplicate) {
                    if (g_duplicateIconData.d2dBitmap) { g_duplicateIconData.d2dBitmap->Release(); g_duplicateIconData.d2dBitmap = nullptr; }
                    g_duplicateIconData.cachedBitmap = nullptr;
                    g_duplicateIconData.sourceImage = nullptr;
                    g_placingDuplicate = false;
                    SetCursor(LoadCursor(NULL, IDC_ARROW));
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
                PostQuitMessage(0);
                return 0;
            }

            if (g_currentTabIndex >= g_tabs.size()) return 0;

            // Tab/Shift+Tab for tab switching - handle BEFORE empty check so it works on empty tabs
            if (wParam == VK_TAB) {
                bool shiftPressed = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (shiftPressed) {
                    // Shift+Tab = Previous tab
                    if (g_currentTabIndex > 0) {
                        g_currentTabIndex--;
                        g_selectedIconIndex = -1;
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                } else {
                    // Tab = Next tab
                    if (g_currentTabIndex < g_tabs.size() - 1) {
                        g_currentTabIndex++;
                        g_selectedIconIndex = -1;
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                }
                return 0;
            }

            // Page Up/Down for tab switching - handle BEFORE empty check so it works on empty tabs
            if (wParam == VK_PRIOR) { // Page Up
                if (g_currentTabIndex > 0) {
                    g_currentTabIndex--;
                    g_selectedIconIndex = -1; // Reset selection on tab change
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
            if (wParam == VK_NEXT) { // Page Down
                if (g_currentTabIndex < g_tabs.size() - 1) {
                    g_currentTabIndex++;
                    g_selectedIconIndex = -1; // Reset selection on tab change
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }

            auto& icons = g_tabs[g_currentTabIndex].icons;
            if (icons.empty()) return 0;

            g_lastKeyboardActivity = GetTickCount();

            // Enter to launch selected icon
            if (wParam == VK_RETURN) {
                if (g_selectedIconIndex >= 0 && g_selectedIconIndex < icons.size()) {
                    LaunchItem(icons[g_selectedIconIndex]);
                }
                return 0;
            }

            // Arrow key navigation with angle-based directional preference
            if (wParam == VK_DOWN || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_LEFT) {
                const float PI = 3.14159265f;

                // Select starting icon if nothing selected
                if (g_selectedIconIndex == -1) {
                    if (wParam == VK_DOWN || wParam == VK_RIGHT) {
                        // Top-right icon
                        float minY = FLT_MAX, maxX = -FLT_MAX;
                        for (size_t i = 0; i < icons.size(); i++) {
                            if (icons[i].y < minY || (icons[i].y == minY && icons[i].x > maxX)) {
                                minY = icons[i].y; maxX = icons[i].x;
                                g_selectedIconIndex = (int)i;
                            }
                        }
                    } else {
                        // Bottom-left icon
                        float maxY = -FLT_MAX, minX = FLT_MAX;
                        for (size_t i = 0; i < icons.size(); i++) {
                            if (icons[i].y > maxY || (icons[i].y == maxY && icons[i].x < minX)) {
                                maxY = icons[i].y; minX = icons[i].x;
                                g_selectedIconIndex = (int)i;
                            }
                        }
                    }
                } else {
                    // Find best icon using angle-weighted distance
                    Icon& current = icons[g_selectedIconIndex];
                    float cx = current.x + current.size / 2.0f;
                    float cy = current.y + current.size / 2.0f;

                    // Target angle for each direction (0=right, PI/2=down, PI=left, 3PI/2=up)
                    float targetAngle = 0;
                    if (wParam == VK_RIGHT) targetAngle = 0;
                    else if (wParam == VK_DOWN) targetAngle = PI / 2.0f;
                    else if (wParam == VK_LEFT) targetAngle = PI;
                    else if (wParam == VK_UP) targetAngle = 3.0f * PI / 2.0f;

                    int bestIndex = -1;
                    float bestScore = FLT_MAX;

                    for (size_t i = 0; i < icons.size(); i++) {
                        if ((int)i == g_selectedIconIndex) continue;

                        float tx = icons[i].x + icons[i].size / 2.0f;
                        float ty = icons[i].y + icons[i].size / 2.0f;
                        float dx = tx - cx;
                        float dy = ty - cy;

                        // Calculate angle to target icon
                        float angle = atan2f(dy, dx);
                        if (angle < 0) angle += 2.0f * PI;

                        // Calculate angular difference
                        float angleDiff = angle - targetAngle;
                        if (angleDiff > PI) angleDiff -= 2.0f * PI;
                        if (angleDiff < -PI) angleDiff += 2.0f * PI;
                        angleDiff = fabsf(angleDiff);

                        // Only consider icons within 90 degree cone (PI/2 radians)
                        if (angleDiff > PI / 2.0f) continue;

                        // Distance score
                        float dist = sqrtf(dx*dx + dy*dy);

                        // Combined score: direction MUST be respected
                        // Use exponential penalty for angular deviation
                        // angleDiff ranges from 0 (perfect) to PI/2 (edge of cone)
                        // Normalize to 0-1 range
                        float angleNorm = angleDiff / (PI / 2.0f); // 0.0 = perfect, 1.0 = edge

                        // Exponential penalty: even small deviations are heavily penalized
                        // pow(10, angleNorm) gives: 0° = 1x, 45° = 3.16x, 90° = 10x penalty
                        float anglePenalty = powf(10.0f, angleNorm);

                        float score = dist * anglePenalty;

                        if (score < bestScore) {
                            bestScore = score;
                            bestIndex = (int)i;
                        }
                    }

                    if (bestIndex != -1) g_selectedIconIndex = bestIndex;
                }

                // Physics impulse for keyboard navigation
                if (g_selectedIconIndex >= 0 && g_selectedIconIndex < (int)icons.size()) {
                    { float mr = icons[g_selectedIconIndex].size / 64.0f; icons[g_selectedIconIndex].physVel += PHYS_KEY_IMPULSE / (mr * mr); }
                }
                StartPhysicsTimer(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        return 0;

    case WM_GETMINMAXINFO:
    {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        float maxRight = 250.0f;  // base minimum width
        float maxBottom = 200.0f; // base minimum height

        for (const auto& tab : g_tabs) {
            for (const auto& icon : tab.icons) {
                float right = icon.x + icon.size + 25.0f;
                float bottom = icon.y + icon.size + 50.0f;
                if (right > maxRight) maxRight = right;
                if (bottom > maxBottom) maxBottom = bottom;
            }
            for (const auto& cell : tab.gridCells) {
                float right = cell.x + cell.width + 5.0f;
                float bottom = cell.y + cell.height + 5.0f;
                if (right > maxRight) maxRight = right;
                if (bottom > maxBottom) maxBottom = bottom;
            }
        }

        mmi->ptMinTrackSize.x = (LONG)maxRight;
        mmi->ptMinTrackSize.y = (LONG)maxBottom;
        return 0;
    }

    case WM_PYTHON_ERROR:
    {
        auto* info = reinterpret_cast<PyErrorInfo*>(lParam);
        if (!info->missingPackages.empty()) {
            PipInstallDialog::Show(hwnd, info); // takes ownership of info
        } else {
            PythonErrorDialog::Show(hwnd, info);
            delete info;
        }
        return 0;
    }
    case WM_DESTROY:
        g_isShuttingDown = true;
        g_iconLoadGeneration.fetch_add(1);
        if (g_physicsTimerActive) {
            KillTimer(hwnd, ID_KEYBOARD_PULSE_TIMER);
            g_physicsTimerActive = false;
        }
        DisableHighResolutionTimer();
        WaitForIconLoadsToFinish();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    // Debug console disabled for release version
    // AllocConsole(); freopen("CONOUT$", "w", stdout); std::cout << "Starting MenyApp Native v2.9..." << std::endl;

    // Initialize COM for IShellLink
    CoInitialize(NULL);

    // High-precision timer setup
    g_initialShowCmd = nCmdShow;
    QueryPerformanceFrequency(&g_perfFreq);
    QueryPerformanceCounter(&g_lastPhysTick);

    GdiplusStartupInput gdiplusStartupInput; ULONG_PTR gdiplusToken; GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);

    // Initialize Direct2D and DirectWrite
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2dFactory);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g_dwriteFactory));

    // Create text formats (device-independent)
    if (g_dwriteFactory) {
        g_dwriteFactory->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"en-us", &g_fmtTitle);
        g_dwriteFactory->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.3f, L"en-us", &g_fmtTab);
        g_dwriteFactory->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &g_fmtReg);
        g_dwriteFactory->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_ITALIC, DWRITE_FONT_STRETCH_NORMAL, 13.3f, L"en-us", &g_fmtItalic);
        if (g_fmtTab) { g_fmtTab->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); g_fmtTab->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); }
        if (g_fmtReg) { g_fmtReg->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); }
    }

    // Dash stroke style for grid cells
    if (g_d2dFactory) {
        float dashes[] = { 4.0f, 4.0f };
        g_d2dFactory->CreateStrokeStyle(
            D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f),
            dashes, 2, &g_dashStroke);
    }

    WNDCLASSW wc = { }; wc.lpfnWndProc = WindowProc; wc.hInstance = hInstance; wc.lpszClassName = L"MenyAppNativeClass";
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    // Background brush to match app theme (RGB 30,30,30) logic
    g_hbrBackground = CreateSolidBrush(RGB(30, 30, 30));
    wc.hbrBackground = g_hbrBackground;

    std::wstring exeDir = GetExePath();
    std::wstring iconPath = exeDir + L"\\icon.ico";

    // Load Icon for Class Registration (Taskbar)
    wc.hIcon = LoadIcon(hInstance, MAKEINTRESOURCE(1)); // Try Resource First
    if (!wc.hIcon && PathFileExistsW(iconPath.c_str())) {
        wc.hIcon = (HICON)LoadImageW(NULL, iconPath.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE | LR_SHARED);
    }
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_ACCEPTFILES | WS_EX_LAYERED, L"MenyAppNativeClass", L"MenyApp Native v2", WS_POPUP | WS_THICKFRAME, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700, NULL, NULL, hInstance, NULL);
    if (hwnd == NULL) return 0;
    g_mainHwnd = hwnd;
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    ShowMainWindowWhenReady(hwnd);
    MSG msg = { }; while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    ClearData();
    DiscardD2DResources();
    if (g_dashStroke) g_dashStroke->Release();
    if (g_fmtTitle) g_fmtTitle->Release();
    if (g_fmtTab) g_fmtTab->Release();
    if (g_fmtReg) g_fmtReg->Release();
    if (g_fmtItalic) g_fmtItalic->Release();
    if (g_dwriteFactory) g_dwriteFactory->Release();
    if (g_d2dFactory) g_d2dFactory->Release();
    if (g_hbrBackground) { DeleteObject(g_hbrBackground); g_hbrBackground = NULL; }
    DisableHighResolutionTimer();
    GdiplusShutdown(gdiplusToken); CoUninitialize(); return 0;
}
