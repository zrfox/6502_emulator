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
//                                       Tab     fast forward while held
//                                       F5 / F8 save / load state
//                                       L       light gun (mouse) as controller 2
//                                       F11     full screen (Esc leaves it)
//
// Xbox-compatible gamepads work too: the first is player 1, the second player 2.
// Battery saves go to <rom name>.sav next to the ROM, the save state to <rom name>.state.
//
// Build with the nes_window project in 6502_emulator.sln, or from a "Developer Command Prompt" in
// the repository root:
//   cl /nologo /EHsc /O2 /std:c++17 /W4 app\nes_window.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:nes_window.exe

#ifndef UNICODE
#define UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <xinput.h>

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
#pragma comment(lib, "xinput.lib")

namespace
{
    // NTSC: 1.789773 MHz CPU, 29780.5 CPU cycles per frame
    constexpr double kFramesPerSecond = 60.0988;

    enum Command : WORD { kOpen = 1, kExit, kReset, kPause, kAdvance, kMute, kSaveState, kLoadState, kZapper, kFullScreen };

    constexpr int kFastForwardSpeed = 4;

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
        HMENU menu = nullptr;      // not attached to the window in full screen
        std::unique_ptr<Nes> nes;
        std::filesystem::path romPath;
        std::vector<uint8_t> savedRam;   // battery RAM as it is in the .sav file
        std::wstring notice;             // shown in the title for a moment
        double noticeEnd = 0;
        bool paused = false;
        bool muted = false;
        AudioPlayer audio;

        // per controller port
        uint8_t held[2] = {};      // buttons whose key is down now
        uint8_t tapped[2] = {};    // buttons pressed since the last frame, so a very short tap still counts
        double  nextPadSearch[2] = {};

        bool fastForward = false;
        bool zapper = false;
        bool triggerHeld = false, triggerTapped = false;

        bool fullScreen = false;
        WINDOWPLACEMENT windowed = {};   // where to go back to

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
            title = g_app.romPath.filename().wstring();
            if (g_app.nes->cpu().isJammed())
                title += L" - CPU jammed";
            if (g_app.paused)
                title += L" - paused (frame " + std::to_wstring(g_app.nes->ppu().frameCount()) + L")";
            else if (g_app.fps)
                title += L" - " + std::to_wstring(g_app.fps) + L" fps";
            if (now() < g_app.noticeEnd)
                title += L" - " + g_app.notice;
        }
        SetWindowTextW(g_app.window, title.c_str());
    }

    void showNotice(const std::wstring& text)
    {
        g_app.notice = text;
        g_app.noticeEnd = now() + 3;
        updateTitle();
    }

    // ---- files ----

    bool readFile(const std::filesystem::path& path, std::vector<uint8_t>& data)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return false;
        data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return !file.bad();
    }

    // Writes a new file first and then swaps it in, so a crash can't leave half a save behind
    bool writeFile(const std::filesystem::path& path, const uint8_t* data, size_t size)
    {
        std::filesystem::path temporary = path;
        temporary += L".tmp";
        {
            std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
            file.close();
            if (!file)
            {
                DeleteFileW(temporary.c_str());
                return false;
            }
        }
        return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }

    std::filesystem::path besideRom(const wchar_t* extension)
    {
        std::filesystem::path path = g_app.romPath;
        return path.replace_extension(extension);
    }

    void loadBattery()
    {
        Cartridge& cartridge = *g_app.nes->bus().cartridge();
        std::vector<uint8_t> data;
        if (cartridge.hasBattery() && readFile(besideRom(L".sav"), data))
            std::copy_n(data.begin(), std::min(data.size(), cartridge.prgRam().size()), cartridge.prgRam().begin());
        g_app.savedRam = cartridge.prgRam();
    }

    // writes the battery RAM if the game has changed it
    void saveBattery()
    {
        if (!g_app.nes || !g_app.nes->bus().cartridge()->hasBattery())
            return;
        const std::vector<uint8_t>& ram = g_app.nes->bus().cartridge()->prgRam();
        if (ram == g_app.savedRam)
            return;

        // Some boards get more RAM here than most of their games had. Leave out 8 KB banks that were never
        // used, so the file has the usual size and other emulators can read it.
        size_t size = ram.size();
        while (size > 0x2000 && std::all_of(ram.begin() + static_cast<std::ptrdiff_t>(size - 0x2000),
            ram.begin() + static_cast<std::ptrdiff_t>(size), [](uint8_t b) { return b == 0; }))
            size -= 0x2000;
        if (writeFile(besideRom(L".sav"), ram.data(), size))
            g_app.savedRam = ram;
        else
            showNotice(L"can't write the .sav file");
    }

    // ---- picture ----

    // Where the picture goes in the window: the largest whole-number scale that fits, so every NES pixel
    // has the same size
    RECT pictureRect()
    {
        RECT client;
        GetClientRect(g_app.window, &client);
        const int width = client.right, height = client.bottom;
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
        return { left, top, left + drawWidth, top + drawHeight };
    }

    void paint(HDC dc)
    {
        RECT client;
        GetClientRect(g_app.window, &client);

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

        const RECT picture = pictureRect();
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = Ppu::kWidth;
        info.bmiHeader.biHeight = -Ppu::kHeight;   // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, picture.left, picture.top, picture.right - picture.left, picture.bottom - picture.top, 0, 0, Ppu::kWidth, Ppu::kHeight,
            g_app.pixels, &info, DIB_RGB_COLORS, SRCCOPY);

        // only the border around the picture: clearing behind it would flicker
        ExcludeClipRect(dc, picture.left, picture.top, picture.right, picture.bottom);
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }

    // ---- emulation ----

    uint8_t gamepadButtons(int port)
    {
        // asking for a gamepad that isn't there is slow, so only look for one every two seconds
        if (now() < g_app.nextPadSearch[port] || GetForegroundWindow() != g_app.window)
            return 0;
        XINPUT_STATE state = {};
        if (XInputGetState(static_cast<DWORD>(port), &state) != ERROR_SUCCESS)
        {
            g_app.nextPadSearch[port] = now() + 2;
            return 0;
        }

        // X and A lie like the NES controller's B and A
        static constexpr struct { WORD pad; uint8_t button; } map[] = {
            { XINPUT_GAMEPAD_A, Controller::A }, { XINPUT_GAMEPAD_B, Controller::A },
            { XINPUT_GAMEPAD_X, Controller::B }, { XINPUT_GAMEPAD_Y, Controller::B },
            { XINPUT_GAMEPAD_BACK, Controller::Select }, { XINPUT_GAMEPAD_START, Controller::Start },
            { XINPUT_GAMEPAD_DPAD_UP, Controller::Up }, { XINPUT_GAMEPAD_DPAD_DOWN, Controller::Down },
            { XINPUT_GAMEPAD_DPAD_LEFT, Controller::Left }, { XINPUT_GAMEPAD_DPAD_RIGHT, Controller::Right },
        };
        uint8_t buttons = 0;
        for (const auto& m : map)
            if (state.Gamepad.wButtons & m.pad)
                buttons |= m.button;
        constexpr int stick = 16000;   // about half way
        if (state.Gamepad.sThumbLX < -stick) buttons |= Controller::Left;
        if (state.Gamepad.sThumbLX > stick)  buttons |= Controller::Right;
        if (state.Gamepad.sThumbLY < -stick) buttons |= Controller::Down;
        if (state.Gamepad.sThumbLY > stick)  buttons |= Controller::Up;
        return buttons;
    }

    void aimZapper()
    {
        NesBus::Zapper& zapper = g_app.nes->bus().zapper();
        zapper.connected = g_app.zapper;
        zapper.trigger = g_app.triggerHeld || g_app.triggerTapped;
        g_app.triggerTapped = false;

        const RECT picture = pictureRect();
        POINT mouse = {};
        GetCursorPos(&mouse);
        ScreenToClient(g_app.window, &mouse);
        zapper.x = zapper.y = -1;
        if (PtInRect(&picture, mouse))
        {
            zapper.x = (mouse.x - picture.left) * Ppu::kWidth / (picture.right - picture.left);
            zapper.y = (mouse.y - picture.top) * Ppu::kHeight / (picture.bottom - picture.top);
        }
    }

    uint8_t controllerButtons(int port)
    {
        uint8_t buttons = g_app.held[port] | g_app.tapped[port] | gamepadButtons(port);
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
        const double adjustment = g_app.audio.submit(samples, count);
        // fast forward makes fewer samples per frame: the sound speeds up, like a tape
        g_app.nes->apu().setRateAdjustment(adjustment / (g_app.fastForward ? kFastForwardSpeed : 1));
    }

    void showPicture()
    {
        const uint8_t* frame = g_app.nes->ppu().frame();
        const uint32_t* palette = Ppu::masterPalette();
        for (int i = 0; i < Ppu::kWidth * Ppu::kHeight; i++)
            g_app.pixels[i] = palette[frame[i] & 0x3F];
        InvalidateRect(g_app.window, nullptr, FALSE);
        UpdateWindow(g_app.window);
    }

    void runFrames(int count)
    {
        for (int i = 0; i < count; i++)
        {
            for (int port = 0; port < 2; port++)
                g_app.nes->setButtons(port, controllerButtons(port));
            aimZapper();
            g_app.nes->runFrame();
        }

        if (g_app.paused)   // advancing frame by frame: 1/60 s of sound would only be a click
            g_app.nes->apu().readSamples(nullptr, AudioPlayer::kMaxSamples);
        else
            playSound();
        showPicture();
    }

    void setPaused(bool paused)
    {
        g_app.paused = paused;
        CheckMenuItem(g_app.menu, kPause, paused ? MF_CHECKED : MF_UNCHECKED);
        updateTitle();
    }

    void releaseKeys()
    {
        for (int port = 0; port < 2; port++)
            g_app.held[port] = g_app.tapped[port] = 0;
        g_app.fastForward = false;
        g_app.triggerHeld = g_app.triggerTapped = false;
    }

    void saveState()
    {
        const std::vector<uint8_t> state = g_app.nes->saveState();
        showNotice(writeFile(besideRom(L".state"), state.data(), state.size()) ? L"state saved" : L"can't write the .state file");
    }

    void loadState()
    {
        std::vector<uint8_t> state;
        std::string error;
        if (!readFile(besideRom(L".state"), state))
            showNotice(L"no saved state for this game");
        else if (!g_app.nes->loadState(state, error))
            showNotice(std::wstring(error.begin(), error.end()));
        else
        {
            showPicture();
            showNotice(L"state loaded");
        }
    }

    void openRom(const std::filesystem::path& path)
    {
        std::string error;
        std::unique_ptr<Cartridge> cartridge;
        std::vector<uint8_t> data;
        if (readFile(path, data))   // not Cartridge::fromFile, which can't take a Unicode path
            cartridge = Cartridge::fromINes(data.data(), data.size(), error);
        else
            error = "could not open the file";

        if (!cartridge)   // whatever was running keeps running
        {
            std::wstring message = path.wstring() + L"\n\n" + std::wstring(error.begin(), error.end());
            MessageBoxW(g_app.window, message.c_str(), L"Can't play this ROM", MB_OK | MB_ICONERROR);
            return;
        }

        saveBattery();              // of the game that was running
        g_app.nes = std::make_unique<Nes>(std::move(cartridge));
        g_app.romPath = std::filesystem::absolute(path);
        loadBattery();
        g_app.nes->apu().setSampleRate(AudioPlayer::kSampleRate);
        g_app.nes->reset();
        g_app.fps = 0;
        releaseKeys();
        for (WORD command : { kReset, kPause, kAdvance, kSaveState, kLoadState })
            EnableMenuItem(g_app.menu, command, MF_ENABLED);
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

    void setFullScreen(bool on)
    {
        if (on == g_app.fullScreen)
            return;
        g_app.fullScreen = on;
        if (on)
        {
            g_app.windowed.length = sizeof(g_app.windowed);
            GetWindowPlacement(g_app.window, &g_app.windowed);
            MONITORINFO monitor = {};
            monitor.cbSize = sizeof(monitor);
            GetMonitorInfoW(MonitorFromWindow(g_app.window, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT& r = monitor.rcMonitor;
            SetMenu(g_app.window, nullptr);
            SetWindowLongPtrW(g_app.window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(g_app.window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        }
        else
        {
            SetWindowLongPtrW(g_app.window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetMenu(g_app.window, g_app.menu);
            SetWindowPlacement(g_app.window, &g_app.windowed);
            SetWindowPos(g_app.window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
    }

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
            CheckMenuItem(g_app.menu, kMute, g_app.muted ? MF_CHECKED : MF_UNCHECKED);
        }
        else if (command == kFullScreen)
            setFullScreen(!g_app.fullScreen);
        else if (command == kZapper)
        {
            g_app.zapper = !g_app.zapper;
            CheckMenuItem(g_app.menu, kZapper, g_app.zapper ? MF_CHECKED : MF_UNCHECKED);
            showNotice(g_app.zapper ? L"light gun on: aim and shoot with the mouse" : L"light gun off");
        }
        else if (!g_app.nes)
            return;
        else if (command == kSaveState)
            saveState();
        else if (command == kLoadState)
            loadState();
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
                runFrames(1);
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
            if (wParam == VK_TAB)
            {
                g_app.fastForward = message == WM_KEYDOWN;
                return 0;
            }
            if (wParam == VK_ESCAPE && message == WM_KEYDOWN)
                setFullScreen(false);
            if (onKey(lParam, message == WM_KEYDOWN))
                return 0;
            break;
        case WM_KILLFOCUS:       // the key-up messages will go somewhere else
        case WM_ENTERMENULOOP:
            releaseKeys();
            break;
        case WM_LBUTTONDOWN:
            g_app.triggerHeld = g_app.triggerTapped = true;
            SetCapture(window);      // to hear about the button going up outside the window
            return 0;
        case WM_LBUTTONUP:
            g_app.triggerHeld = false;
            ReleaseCapture();
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && (g_app.zapper || g_app.fullScreen))
            {
                SetCursor(g_app.zapper ? LoadCursorW(nullptr, IDC_CROSS) : nullptr);
                return TRUE;
            }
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
        case WM_ENDSESSION:          // Windows is shutting down
            if (wParam)
                saveBattery();
            return 0;
        case WM_DESTROY:
            saveBattery();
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
        AppendMenuW(console, MF_STRING | MF_GRAYED, kSaveState, L"&Save state\tF5");
        AppendMenuW(console, MF_STRING | MF_GRAYED, kLoadState, L"&Load state\tF8");
        AppendMenuW(console, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(console, MF_STRING, kZapper, L"Light &gun as controller 2\tL");
        AppendMenuW(console, MF_STRING, kMute, L"&Mute\tM");
        AppendMenuW(console, MF_STRING, kFullScreen, L"&Full screen\tF11");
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

        g_app.menu = createMenu();
        const DWORD style = WS_OVERLAPPEDWINDOW;
        g_app.window = CreateWindowExW(WS_EX_ACCEPTFILES, windowClass.lpszClassName, L"NES", style,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, g_app.menu, instance, nullptr);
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
        double lastFrame = nextFrame;
        int framesCounted = 0;
        double nextBatterySave = nextFrame;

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
            // racing through the frames that were missed. A PC that is too slow also gets here, but its
            // frames keep coming, so they still count towards the speed in the title.
            if (time - nextFrame > 0.1)
            {
                nextFrame = time;
                if (time - lastFrame > 0.1)
                {
                    countStart = time;
                    framesCounted = 0;
                }
            }
            lastFrame = time;
            nextFrame += framePeriod;
            const int frames = g_app.fastForward ? kFastForwardSpeed : 1;
            runFrames(frames);

            framesCounted += frames;
            if (time >= nextBatterySave)
            {
                nextBatterySave = time + 5;
                saveBattery();
            }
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
        { FVIRTKEY,            'L', kZapper },
        { FVIRTKEY,            VK_F5, kSaveState },
        { FVIRTKEY,            VK_F8, kLoadState },
        { FVIRTKEY,            VK_F11, kFullScreen },
        { FVIRTKEY | FALT,     VK_RETURN, kFullScreen },
    };
    HACCEL accelerators = CreateAcceleratorTableW(keys, static_cast<int>(std::size(keys)));
    const int result = mainLoop(accelerators);
    DestroyAcceleratorTable(accelerators);
    return result;
}
