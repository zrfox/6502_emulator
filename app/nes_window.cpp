// Plays a ROM in a window, in real time, with the keyboard as both controllers.
//
//   nes_window [rom.nes]
//
// A ROM can also be opened with Ctrl+O or dropped onto the window.
//
//            player 1     player 2
//   D-pad    arrows       W A S D       Ctrl+O  open a ROM
//   A / B    X / Z        G / F         Ctrl+R  reset
//   Start    Enter        T             P       pause / resume
//   Select   Right Shift  R             N       pause, then advance one frame per press
//                                       M       mute
//
// Build with the nes_window project in 6502_emulator.sln, or from a "Developer Command Prompt" in
// the repository root:
//   cl /nologo /EHsc /O2 /std:c++17 /W4 app\nes_window.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp CPU_6502.cpp /Fe:nes_window.exe

#ifndef UNICODE
#define UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "../Nes.h"
#include "AudioPlayer.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
    // NTSC: 1.789773 MHz CPU, 29780.5 CPU cycles per frame
    constexpr double kFramesPerSecond = 60.0988;

    enum Command : WORD { kOpen = 1, kExit, kReset, kPause, kAdvance, kMute };

    // Keys are matched by scan code, i.e. by position, so Z X and W A S D keep their shape on every layout.
    constexpr WORD kExtended = 0x100;
    constexpr struct { WORD scanCode; int port; uint8_t button; } kKeys[] = {
        { 0x2D,             0, Controller::A },        // X
        { 0x2C,             0, Controller::B },        // Z
        { 0x36,             0, Controller::Select },   // right Shift
        { 0x1C,             0, Controller::Start },    // Enter
        { 0x48 | kExtended, 0, Controller::Up },
        { 0x50 | kExtended, 0, Controller::Down },
        { 0x4B | kExtended, 0, Controller::Left },
        { 0x4D | kExtended, 0, Controller::Right },

        { 0x22,             1, Controller::A },        // G
        { 0x21,             1, Controller::B },        // F
        { 0x13,             1, Controller::Select },   // R
        { 0x14,             1, Controller::Start },    // T
        { 0x11,             1, Controller::Up },       // W
        { 0x1F,             1, Controller::Down },     // S
        { 0x1E,             1, Controller::Left },     // A
        { 0x20,             1, Controller::Right },    // D
    };

    struct App
    {
        HWND window = nullptr;
        std::unique_ptr<Nes> nes;
        std::wstring romName;
        bool paused = false;
        bool muted = false;
        AudioPlayer audio;

        // per controller port
        uint8_t held[2] = {};      // buttons whose key is down now
        uint8_t tapped[2] = {};    // buttons pressed since the last frame, so a very short tap still counts

        uint32_t pixels[Ppu::kWidth * Ppu::kHeight] = {};
        int fps = 0;
    };
    App g_app;

    double now()
    {
        static const double period = [] {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            return 1.0 / static_cast<double>(f.QuadPart);
        }();
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return static_cast<double>(t.QuadPart) * period;
    }

    void updateTitle()
    {
        std::wstring title = L"NES";
        if (g_app.nes)
        {
            title = g_app.romName;
            if (g_app.nes->cpu().isJammed())
                title += L" - CPU jammed";
            if (g_app.paused)
                title += L" - paused (frame " + std::to_wstring(g_app.nes->ppu().frameCount()) + L")";
            else if (g_app.fps)
                title += L" - " + std::to_wstring(g_app.fps) + L" fps";
        }
        SetWindowTextW(g_app.window, title.c_str());
    }

    // ---- picture ----

    void paint(HDC dc)
    {
        RECT client;
        GetClientRect(g_app.window, &client);
        const int width = client.right, height = client.bottom;

        if (!g_app.nes)
        {
            FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(200, 200, 200));
            HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
            DrawTextW(dc, L"Drop a .nes file here, or press Ctrl+O", -1, &client,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, oldFont);
            return;
        }

        // the largest whole-number scale that fits, so every NES pixel has the same size
        int drawWidth, drawHeight;
        const int scale = std::min(width / Ppu::kWidth, height / Ppu::kHeight);
        if (scale >= 1)
        {
            drawWidth = Ppu::kWidth * scale;
            drawHeight = Ppu::kHeight * scale;
        }
        else
        {
            drawWidth = std::min(width, height * Ppu::kWidth / Ppu::kHeight);
            drawHeight = drawWidth * Ppu::kHeight / Ppu::kWidth;
        }
        const int left = (width - drawWidth) / 2, top = (height - drawHeight) / 2;

        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = Ppu::kWidth;
        info.bmiHeader.biHeight = -Ppu::kHeight;   // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, left, top, drawWidth, drawHeight, 0, 0, Ppu::kWidth, Ppu::kHeight,
            g_app.pixels, &info, DIB_RGB_COLORS, SRCCOPY);

        // only the border around the picture: clearing behind it would flicker
        ExcludeClipRect(dc, left, top, left + drawWidth, top + drawHeight);
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }

    // ---- emulation ----

    uint8_t controllerButtons(int port)
    {
        uint8_t buttons = g_app.held[port] | g_app.tapped[port];
        g_app.tapped[port] = 0;

        // a real D-pad can't press opposite directions together, and some games misbehave if it does
        constexpr uint8_t upDown = Controller::Up | Controller::Down;
        constexpr uint8_t leftRight = Controller::Left | Controller::Right;
        if ((buttons & upDown) == upDown)
            buttons &= ~upDown;
        if ((buttons & leftRight) == leftRight)
            buttons &= ~leftRight;
        return buttons;
    }

    void playSound()
    {
        static float samples[AudioPlayer::kMaxSamples];
        const size_t count = g_app.nes->apu().readSamples(samples, AudioPlayer::kMaxSamples);
        g_app.nes->apu().setRateAdjustment(g_app.audio.submit(samples, count));
    }

    void runFrame()
    {
        for (int port = 0; port < 2; port++)
            g_app.nes->setButtons(port, controllerButtons(port));
        g_app.nes->runFrame();

        const uint8_t* frame = g_app.nes->ppu().frame();
        const uint32_t* palette = Ppu::masterPalette();
        for (int i = 0; i < Ppu::kWidth * Ppu::kHeight; i++)
            g_app.pixels[i] = palette[frame[i] & 0x3F];

        if (g_app.paused)   // advancing frame by frame: 1/60 s of sound would only be a click
            g_app.nes->apu().readSamples(nullptr, AudioPlayer::kMaxSamples);
        else
            playSound();

        InvalidateRect(g_app.window, nullptr, FALSE);
        UpdateWindow(g_app.window);
    }

    void setPaused(bool paused)
    {
        g_app.paused = paused;
        CheckMenuItem(GetMenu(g_app.window), kPause, paused ? MF_CHECKED : MF_UNCHECKED);
        updateTitle();
    }

    void releaseKeys()
    {
        for (int port = 0; port < 2; port++)
            g_app.held[port] = g_app.tapped[port] = 0;
    }

    void openRom(const std::filesystem::path& path)
    {
        std::string error;
        std::unique_ptr<Cartridge> cartridge;
        std::ifstream file(path, std::ios::binary);   // opened here: Cartridge::fromFile can't take a Unicode path
        if (file)
        {
            std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            cartridge = Cartridge::fromINes(reinterpret_cast<const uint8_t*>(data.data()), data.size(), error);
        }
        else
            error = "could not open the file";

        if (!cartridge)   // whatever was running keeps running
        {
            std::wstring message = path.wstring() + L"\n\n" + std::wstring(error.begin(), error.end());
            MessageBoxW(g_app.window, message.c_str(), L"Can't play this ROM", MB_OK | MB_ICONERROR);
            return;
        }

        g_app.nes = std::make_unique<Nes>(std::move(cartridge));
        g_app.nes->apu().setSampleRate(AudioPlayer::kSampleRate);
        g_app.nes->reset();
        g_app.romName = path.filename().wstring();
        g_app.fps = 0;
        releaseKeys();
        for (WORD command : { kReset, kPause, kAdvance })
            EnableMenuItem(GetMenu(g_app.window), command, MF_ENABLED);
        setPaused(false);
    }

    void chooseRom()
    {
        wchar_t path[32768] = L"";
        OPENFILENAMEW dialog = {};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = g_app.window;
        dialog.lpstrFilter = L"NES ROMs (*.nes)\0*.nes\0All files\0*.*\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = static_cast<DWORD>(std::size(path));
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&dialog))
            openRom(path);
    }

    // ---- window ----

    void onCommand(WORD command)
    {
        if (command == kOpen)
            chooseRom();
        else if (command == kExit)
            DestroyWindow(g_app.window);
        else if (command == kMute)
        {
            g_app.muted = !g_app.muted;
            g_app.audio.setMuted(g_app.muted);
            CheckMenuItem(GetMenu(g_app.window), kMute, g_app.muted ? MF_CHECKED : MF_UNCHECKED);
        }
        else if (!g_app.nes)
            return;
        else if (command == kReset)
        {
            g_app.nes->reset();
            updateTitle();
        }
        else if (command == kPause)
            setPaused(!g_app.paused);
        else if (command == kAdvance)
        {
            if (g_app.paused)
                runFrame();
            setPaused(true);
        }
    }

    // returns false for keys that aren't controller buttons
    bool onKey(LPARAM lParam, bool down)
    {
        const WORD scanCode = HIWORD(lParam) & (kExtended | 0xFF);
        for (const auto& key : kKeys)
        {
            if (key.scanCode != scanCode)
                continue;
            if (!down)
                g_app.held[key.port] &= ~key.button;
            else if (!(HIWORD(lParam) & KF_REPEAT))
            {
                g_app.held[key.port] |= key.button;
                g_app.tapped[key.port] |= key.button;
            }
            return true;
        }
        return false;
    }

    LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_KEYDOWN:
        case WM_KEYUP:
            if (onKey(lParam, message == WM_KEYDOWN))
                return 0;
            break;
        case WM_KILLFOCUS:       // the key-up messages will go somewhere else
        case WM_ENTERMENULOOP:
            releaseKeys();
            break;
        case WM_COMMAND:
            onCommand(LOWORD(wParam));
            return 0;
        case WM_DROPFILES:
        {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            std::wstring path(DragQueryFileW(drop, 0, nullptr, 0), L'\0');
            DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size() + 1));
            DragFinish(drop);
            openRom(path);
            return 0;
        }
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            paint(BeginPaint(window, &ps));
            EndPaint(window, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;            // paint() covers everything
        case WM_SIZE:
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED:
        {
            const RECT* r = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    HMENU createMenu()
    {
        HMENU file = CreatePopupMenu();
        AppendMenuW(file, MF_STRING, kOpen, L"&Open ROM...\tCtrl+O");
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_STRING, kExit, L"E&xit");
        HMENU console = CreatePopupMenu();
        AppendMenuW(console, MF_STRING | MF_GRAYED, kReset, L"&Reset\tCtrl+R");
        AppendMenuW(console, MF_STRING | MF_GRAYED, kPause, L"&Pause\tP");
        AppendMenuW(console, MF_STRING | MF_GRAYED, kAdvance, L"&Next frame\tN");
        AppendMenuW(console, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(console, MF_STRING, kMute, L"&Mute\tM");
        HMENU menu = CreateMenu();
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(console), L"&Console");
        return menu;
    }

    bool createWindow(HINSTANCE instance)
    {
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = windowProc;
        windowClass.hInstance = instance;
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = L"NesWindow";
        if (!RegisterClassExW(&windowClass))
            return false;

        const DWORD style = WS_OVERLAPPEDWINDOW;
        g_app.window = CreateWindowExW(WS_EX_ACCEPTFILES, windowClass.lpszClassName, L"NES", style,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, createMenu(), instance, nullptr);
        if (!g_app.window)
            return false;

        // 3x (more on a high-DPI screen), or less if that doesn't fit; centred
        const UINT dpi = GetDpiForWindow(g_app.window);
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof(monitor);
        GetMonitorInfoW(MonitorFromWindow(g_app.window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& work = monitor.rcWork;
        for (int scale = std::max(1, static_cast<int>(3 * dpi / 96)); scale >= 1; scale--)
        {
            RECT r = { 0, 0, Ppu::kWidth * scale, Ppu::kHeight * scale };
            AdjustWindowRectExForDpi(&r, style, TRUE, WS_EX_ACCEPTFILES, dpi);
            const int width = r.right - r.left, height = r.bottom - r.top;
            const int spareX = work.right - work.left - width, spareY = work.bottom - work.top - height;
            if (scale > 1 && (spareX < 0 || spareY < 0))
                continue;
            SetWindowPos(g_app.window, nullptr, work.left + spareX / 2, work.top + spareY / 2, width, height,
                SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        }
        return true;
    }

    // Handles messages, and runs one frame every 1/60.0988 s while a ROM is playing.
    int mainLoop(HACCEL accelerators)
    {
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer)   // before Windows 10 1803
            timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

        constexpr double framePeriod = 1.0 / kFramesPerSecond;
        double nextFrame = now();
        double countStart = nextFrame;
        int framesCounted = 0;

        for (;;)
        {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
                    CloseHandle(timer);
                    return static_cast<int>(message.wParam);
                }
                if (!TranslateAcceleratorW(g_app.window, accelerators, &message))
                {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
            }

            if (!g_app.nes || g_app.paused)
            {
                WaitMessage();
                nextFrame = countStart = now();
                framesCounted = 0;
                continue;
            }

            double time = now();
            if (time < nextFrame)
            {
                LARGE_INTEGER due;   // negative: relative, in 100 ns units
                due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>((nextFrame - time) * 1e7));
                SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
                MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }

            // After a long stall (window dragged, menu or dialog open) carry on from here instead of
            // racing through the frames that were missed.
            if (time - nextFrame > 0.1)
            {
                nextFrame = countStart = time;
                framesCounted = 0;
            }
            nextFrame += framePeriod;
            runFrame();

            framesCounted++;
            if (time - countStart >= 1.0)
            {
                g_app.fps = static_cast<int>(framesCounted / (time - countStart) + 0.5);
                countStart = time;
                framesCounted = 0;
                updateTitle();
            }
        }
    }
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int show)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))   // for XAudio2 and the file dialog
        return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!createWindow(instance))
        return 1;
    ShowWindow(g_app.window, show);

    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc))
    {
        if (argc > 1)
            openRom(argv[1]);
        LocalFree(argv);
    }

    ACCEL keys[] = {
        { FVIRTKEY | FCONTROL, 'O', kOpen },
        { FVIRTKEY | FCONTROL, 'R', kReset },
        { FVIRTKEY,            'P', kPause },
        { FVIRTKEY,            'N', kAdvance },
        { FVIRTKEY,            'M', kMute },
    };
    HACCEL accelerators = CreateAcceleratorTableW(keys, static_cast<int>(std::size(keys)));
    const int result = mainLoop(accelerators);
    DestroyAcceleratorTable(accelerators);
    return result;
}
