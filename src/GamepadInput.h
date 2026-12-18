#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

struct GamepadState {
    bool connected = false;
    bool isXInput  = false;

    // Continuous axes [-1 .. +1]
    float moveX    = 0.0f; // Left stick X (strafe)
    float moveY    = 0.0f; // Left stick Y (forward / backward)
    float lookX    = 0.0f; // Right stick X (camera yaw)
    float lookY    = 0.0f; // Right stick Y (camera pitch)
    float vertical = 0.0f; // RT / R2 / A — up (+1), LT / L2 / B — down (-1)
    bool  sprint   = false; // RB / R1

    // Rising-edge gameplay actions
    bool toggleBiome     = false; // Y / Triangle
    bool togglePostFx    = false; // X / Square
    bool summonWhale     = false; // LB / L1
    bool cycleCamera     = false; // L3 (left stick click, matches C)
    bool toggleHud       = false; // Back / View / Share
    bool toggleMenu      = false; // Start / Menu / Options (matches Esc)
    bool toggleWireframe = false; // R3 (right stick click, matches F)
    bool toggleShadows   = false; // D-Pad Left
    bool toggleMute      = false; // D-Pad Right
    bool volumeUp        = false; // D-Pad Up
    bool volumeDown      = false; // D-Pad Down

    // Rising-edge UI / Menu navigation
    bool menuConfirm     = false; // A / Cross
    bool menuBack        = false; // B / Circle
    bool tabPrev         = false; // LB / L1
    bool tabNext         = false; // RB / R1
};

class GamepadInput {
public:
    static constexpr int MAX_GAMEPADS = 2;

    GamepadInput() {
#ifdef _WIN32
        const char* xinputDlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
        for (const char* name : xinputDlls) {
            m_xinputLib = LoadLibraryA(name);
            if (m_xinputLib) {
                m_fnGetState = reinterpret_cast<FnXInputGetState>(
                    GetProcAddress(m_xinputLib, "XInputGetState"));
                m_fnSetState = reinterpret_cast<FnXInputSetState>(
                    GetProcAddress(m_xinputLib, "XInputSetState"));
                if (m_fnGetState) break;
                FreeLibrary(m_xinputLib);
                m_xinputLib = nullptr;
            }
        }
        m_winmmLib = LoadLibraryA("winmm.dll");
        if (m_winmmLib) {
            m_fnJoyGetPosEx = reinterpret_cast<FnJoyGetPosEx>(
                GetProcAddress(m_winmmLib, "joyGetPosEx"));
            m_fnJoyGetDevCapsA = reinterpret_cast<FnJoyGetDevCapsA>(
                GetProcAddress(m_winmmLib, "joyGetDevCapsA"));
        }
#endif
    }

    ~GamepadInput() {
        stopRumble();
#ifdef _WIN32
        if (m_xinputLib) FreeLibrary(m_xinputLib);
        if (m_winmmLib)  FreeLibrary(m_winmmLib);
#endif
    }

    // Backwards-compatible single-gamepad poll (returns logical gamepad #0)
    GamepadState poll(float dt) {
        return pollAll(dt)[0];
    }

    // Poll up to MAX_GAMEPADS distinct physical controllers (XInput first, then non-XInput WinMM)
    std::array<GamepadState, MAX_GAMEPADS> pollAll(float dt) {
        std::array<GamepadState, MAX_GAMEPADS> out{};
        m_connectedCount = 0;
        for (auto& b : m_padBindings) {
            b.valid    = false;
            b.isXInput = false;
            b.hwSlot   = -1;
        }

#ifdef _WIN32
        // Decay rumble timers across all hardware XInput slots
        for (int slot = 0; slot < XINPUT_SLOTS; ++slot) {
            auto& hs = m_xinputHw[slot];
            if (hs.rumbleTimer > 0.0f) {
                hs.rumbleTimer -= dt;
                if (hs.rumbleTimer <= 0.0f) {
                    hs.rumbleTimer = 0.0f;
                    setXInputRumble(slot, 0.0f, 0.0f);
                }
            }
        }

        int foundXInput = 0;

        // 1. Primary path: enumerate all connected XInput controllers (slots 0..3)
        if (m_fnGetState) {
            for (int slot = 0; slot < XINPUT_SLOTS; ++slot) {
                XInputStateRaw st{};
                if (m_fnGetState(static_cast<DWORD>(slot), &st) == ERROR_SUCCESS) {
                    ++foundXInput;
                    auto& hs = m_xinputHw[slot];
                    const uint32_t btns    = st.gamepad.wButtons;
                    const uint32_t pressed = hs.connected ? (btns & ~hs.prevButtons) : 0u;
                    hs.connected   = true;
                    hs.prevButtons = btns;

                    if (m_connectedCount < MAX_GAMEPADS) {
                        const int idx = m_connectedCount++;
                        m_padBindings[idx] = {true, true, slot};
                        out[idx] = decodeXInput(st.gamepad, pressed);
                    }
                } else {
                    m_xinputHw[slot].connected   = false;
                    m_xinputHw[slot].prevButtons = 0u;
                }
            }
        }

        // 2. Fallback / secondary path: WinMM (DirectInput / USB HID), excluding XInput duplicates
        if (m_fnJoyGetPosEx && m_connectedCount < MAX_GAMEPADS) {
            if (foundXInput > 0) {
                m_rawInputCacheAge += dt;
                if (!m_rawInputCacheValid || m_rawInputCacheAge >= 2.0f) {
                    refreshXInputVidPidCache();
                    m_rawInputCacheAge   = 0.0f;
                    m_rawInputCacheValid = true;
                }
            }

            for (int slot = 0; slot < WINMM_SLOTS; ++slot) {
                JoyInfoExRaw ji{};
                ji.dwSize  = sizeof(JoyInfoExRaw);
                ji.dwFlags = 0x000000FFu; // JOY_RETURNALL
                if (m_fnJoyGetPosEx(static_cast<UINT>(slot), &ji) != 0) {
                    m_winmmHw[slot].connected   = false;
                    m_winmmHw[slot].prevButtons = 0u;
                    m_winmmHw[slot].prevPovMask = 0u;
                    continue;
                }

                // Skip WinMM slots that mirror an already-polled XInput controller
                if (foundXInput > 0 && isWinmmSlotXInput(slot)) {
                    m_winmmHw[slot].connected   = false;
                    m_winmmHw[slot].prevButtons = 0u;
                    m_winmmHw[slot].prevPovMask = 0u;
                    continue;
                }

                auto& hs = m_winmmHw[slot];
                const uint32_t btns       = ji.dwButtons;
                const uint8_t  povMask    = decodePovMask(ji.dwPOV);
                const uint32_t pressed    = hs.connected ? (btns & ~hs.prevButtons) : 0u;
                const uint8_t  povPressed = hs.connected
                                               ? static_cast<uint8_t>(povMask & ~hs.prevPovMask)
                                               : 0u;
                hs.connected   = true;
                hs.prevButtons = btns;
                hs.prevPovMask = povMask;

                if (m_connectedCount < MAX_GAMEPADS) {
                    const int idx = m_connectedCount++;
                    m_padBindings[idx] = {true, false, slot};
                    out[idx] = decodeWinmm(ji, pressed, povPressed);
                }
            }
        }
#else
        (void)dt;
#endif
        return out;
    }

    void triggerRumble(float lowMotor, float highMotor, float durationSec) {
        triggerRumbleFor(0, lowMotor, highMotor, durationSec);
    }

    void triggerRumbleFor(int padIndex, float lowMotor, float highMotor, float durationSec) {
        if (padIndex < 0 || padIndex >= MAX_GAMEPADS) return;
        const auto& b = m_padBindings[padIndex];
        if (!b.valid || !b.isXInput || b.hwSlot < 0 || b.hwSlot >= XINPUT_SLOTS) return;
        setXInputRumble(b.hwSlot, lowMotor, highMotor);
        m_xinputHw[b.hwSlot].rumbleTimer = std::max(m_xinputHw[b.hwSlot].rumbleTimer, durationSec);
    }

    void stopRumbleFor(int padIndex) {
        if (padIndex < 0 || padIndex >= MAX_GAMEPADS) return;
        const auto& b = m_padBindings[padIndex];
        if (!b.valid || !b.isXInput || b.hwSlot < 0 || b.hwSlot >= XINPUT_SLOTS) return;
        m_xinputHw[b.hwSlot].rumbleTimer = 0.0f;
        setXInputRumble(b.hwSlot, 0.0f, 0.0f);
    }

    void stopRumble() {
        for (int slot = 0; slot < XINPUT_SLOTS; ++slot) {
            m_xinputHw[slot].rumbleTimer = 0.0f;
            setXInputRumble(slot, 0.0f, 0.0f);
        }
    }

    bool isConnected() const { return m_connectedCount > 0; }
    bool isConnected(int padIndex) const {
        return padIndex >= 0 && padIndex < MAX_GAMEPADS && m_padBindings[padIndex].valid;
    }
    bool isXInput(int padIndex) const {
        return padIndex >= 0 && padIndex < MAX_GAMEPADS && m_padBindings[padIndex].valid
               && m_padBindings[padIndex].isXInput;
    }
    int connectedCount() const { return m_connectedCount; }

private:
    static constexpr int XINPUT_SLOTS = 4;
    static constexpr int WINMM_SLOTS  = 8;

    struct PadBinding {
        bool valid    = false;
        bool isXInput = false;
        int  hwSlot   = -1;
    };

    struct XInputHwState {
        bool     connected   = false;
        uint32_t prevButtons = 0u;
        float    rumbleTimer = 0.0f;
    };

    struct WinmmHwState {
        bool     connected   = false;
        uint32_t prevButtons = 0u;
        uint8_t  prevPovMask = 0u;
    };

    static void applyRadialStick(float x, float y, float deadzone, float& outX, float& outY) {
        const float mag = std::sqrt(x * x + y * y);
        if (mag <= deadzone) {
            outX = 0.0f;
            outY = 0.0f;
            return;
        }
        const float norm = std::min(1.0f, (mag - deadzone) / (1.0f - deadzone));
        outX = (x / mag) * norm;
        outY = (y / mag) * norm;
    }

    static float applyLookCurve(float v) {
        const float av = std::abs(v);
        return (v >= 0.0f ? 1.0f : -1.0f) * (av * (0.45f + 0.55f * av));
    }

    static uint8_t decodePovMask(uint32_t pov) {
        if (pov >= 36000u) return 0u;
        uint8_t mask = 0u;
        if (pov <= 4500u || pov >= 31500u) mask |= 0x01u;
        if (pov >= 4500u  && pov <= 13500u) mask |= 0x02u;
        if (pov >= 13500u && pov <= 22500u) mask |= 0x04u;
        if (pov >= 22500u && pov <= 31500u) mask |= 0x08u;
        return mask;
    }

#ifdef _WIN32
    struct XInputGamepadRaw {
        WORD  wButtons;
        BYTE  bLeftTrigger;
        BYTE  bRightTrigger;
        SHORT sThumbLX;
        SHORT sThumbLY;
        SHORT sThumbRX;
        SHORT sThumbRY;
    };
    struct XInputStateRaw {
        DWORD            dwPacketNumber;
        XInputGamepadRaw gamepad;
    };
    struct XInputVibrationRaw {
        WORD wLeftMotorSpeed;
        WORD wRightMotorSpeed;
    };
    struct JoyInfoExRaw {
        DWORD dwSize;
        DWORD dwFlags;
        DWORD dwXpos, dwYpos, dwZpos, dwRpos, dwUpos, dwVpos;
        DWORD dwButtons, dwButtonNumber, dwPOV, dwReserved1, dwReserved2;
    };

    using FnXInputGetState = DWORD(WINAPI*)(DWORD, XInputStateRaw*);
    using FnXInputSetState = DWORD(WINAPI*)(DWORD, XInputVibrationRaw*);
    using FnJoyGetPosEx    = UINT(WINAPI*)(UINT, JoyInfoExRaw*);
    using FnJoyGetDevCapsA = UINT(WINAPI*)(UINT_PTR, LPJOYCAPSA, UINT);

    static GamepadState decodeXInput(const XInputGamepadRaw& gp, uint32_t pressed) {
        GamepadState out{};
        out.connected = true;
        out.isXInput  = true;

        applyRadialStick(gp.sThumbLX / 32767.0f, gp.sThumbLY / 32767.0f, 0.16f, out.moveX, out.moveY);
        applyRadialStick(gp.sThumbRX / 32767.0f, gp.sThumbRY / 32767.0f, 0.16f, out.lookX, out.lookY);
        out.lookX = applyLookCurve(out.lookX);
        out.lookY = applyLookCurve(out.lookY);

        const float lt = (gp.bLeftTrigger  > 20) ? (gp.bLeftTrigger  - 20) / 235.0f : 0.0f;
        const float rt = (gp.bRightTrigger > 20) ? (gp.bRightTrigger - 20) / 235.0f : 0.0f;
        const uint32_t btns = gp.wButtons;

        float vAxis = rt - lt;
        if (btns & 0x1000u) vAxis += 1.0f; // A
        if (btns & 0x2000u) vAxis -= 1.0f; // B
        out.vertical = std::clamp(vAxis, -1.0f, 1.0f);
        out.sprint   = (btns & 0x0200u) != 0; // RB

        out.toggleBiome     = (pressed & 0x8000u) != 0; // Y
        out.togglePostFx    = (pressed & 0x4000u) != 0; // X
        out.summonWhale     = (pressed & 0x0100u) != 0; // LB
        out.cycleCamera     = (pressed & 0x0040u) != 0; // L3
        out.toggleHud       = (pressed & 0x0020u) != 0; // Back / View
        out.toggleMenu      = (pressed & 0x0010u) != 0; // Start / Menu
        out.toggleWireframe = (pressed & 0x0080u) != 0; // R3
        out.volumeUp        = (pressed & 0x0001u) != 0; // D-Pad Up
        out.volumeDown      = (pressed & 0x0002u) != 0; // D-Pad Down
        out.toggleShadows   = (pressed & 0x0004u) != 0; // D-Pad Left
        out.toggleMute      = (pressed & 0x0008u) != 0; // D-Pad Right

        out.menuConfirm     = (pressed & 0x1000u) != 0; // A
        out.menuBack        = (pressed & 0x2000u) != 0; // B
        out.tabPrev         = (pressed & 0x0100u) != 0; // LB
        out.tabNext         = (pressed & 0x0200u) != 0; // RB
        return out;
    }

    static GamepadState decodeWinmm(const JoyInfoExRaw& ji, uint32_t pressed, uint8_t povPressed) {
        GamepadState out{};
        out.connected = true;
        out.isXInput  = false;

        const float lx =  (static_cast<float>(ji.dwXpos) - 32767.5f) / 32767.5f;
        const float ly = -(static_cast<float>(ji.dwYpos) - 32767.5f) / 32767.5f;
        const float rx =  (static_cast<float>(ji.dwZpos) - 32767.5f) / 32767.5f;
        const float ry = -(static_cast<float>(ji.dwRpos) - 32767.5f) / 32767.5f;
        applyRadialStick(lx, ly, 0.18f, out.moveX, out.moveY);
        applyRadialStick(rx, ry, 0.18f, out.lookX, out.lookY);
        out.lookX = applyLookCurve(out.lookX);
        out.lookY = applyLookCurve(out.lookY);

        const uint32_t btns = ji.dwButtons;
        float vAxis = 0.0f;
        if ((btns & (1u << 1)) || (btns & (1u << 7))) vAxis += 1.0f; // Cross / R2
        if ((btns & (1u << 2)) || (btns & (1u << 6))) vAxis -= 1.0f; // Circle / L2
        out.vertical = std::clamp(vAxis, -1.0f, 1.0f);
        out.sprint   = (btns & (1u << 5)) != 0; // R1

        out.togglePostFx    = (pressed & (1u << 0))  != 0; // Square
        out.toggleBiome     = (pressed & (1u << 3))  != 0; // Triangle
        out.summonWhale     = (pressed & (1u << 4))  != 0; // L1
        out.toggleHud       = (pressed & (1u << 8))  != 0; // Share / Create
        out.toggleMenu      = (pressed & (1u << 9))  != 0; // Options
        out.cycleCamera     = (pressed & (1u << 10)) != 0; // L3
        out.toggleWireframe = (pressed & (1u << 11)) != 0; // R3

        out.volumeUp        = (povPressed & 0x01u) != 0; // D-Pad Up
        out.toggleMute      = (povPressed & 0x02u) != 0; // D-Pad Right
        out.volumeDown      = (povPressed & 0x04u) != 0; // D-Pad Down
        out.toggleShadows   = (povPressed & 0x08u) != 0; // D-Pad Left

        out.menuConfirm     = (pressed & (1u << 1)) != 0; // Cross
        out.menuBack        = (pressed & (1u << 2)) != 0; // Circle
        out.tabPrev         = (pressed & (1u << 4)) != 0; // L1
        out.tabNext         = (pressed & (1u << 5)) != 0; // R1
        return out;
    }

    static bool parseHex4AfterTag(const std::string& upper, const char* tag, uint16_t& outVal) {
        const size_t pos = upper.find(tag);
        if (pos == std::string::npos) return false;
        const size_t start = pos + std::char_traits<char>::length(tag);
        if (start + 4 > upper.size()) return false;
        uint16_t val = 0;
        for (size_t i = 0; i < 4; ++i) {
            const char c = upper[start + i];
            uint16_t nibble = 0;
            if (c >= '0' && c <= '9')      nibble = static_cast<uint16_t>(c - '0');
            else if (c >= 'A' && c <= 'F') nibble = static_cast<uint16_t>(10 + (c - 'A'));
            else return false;
            val = static_cast<uint16_t>((val << 4) | nibble);
        }
        outVal = val;
        return true;
    }

    void refreshXInputVidPidCache() {
        m_xinputVidPids.clear();
        UINT numDevices = 0;
        if (GetRawInputDeviceList(nullptr, &numDevices, sizeof(RAWINPUTDEVICELIST)) != 0 || numDevices == 0) {
            return;
        }
        std::vector<RAWINPUTDEVICELIST> list(numDevices);
        if (GetRawInputDeviceList(list.data(), &numDevices, sizeof(RAWINPUTDEVICELIST)) == static_cast<UINT>(-1)) {
            return;
        }
        for (UINT i = 0; i < numDevices; ++i) {
            if (list[i].dwType != RIM_TYPEHID) continue;
            UINT nameLen = 0;
            if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, nullptr, &nameLen) != 0 || nameLen == 0) {
                continue;
            }
            std::string devName(nameLen, '\0');
            if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, devName.data(), &nameLen) == static_cast<UINT>(-1)) {
                continue;
            }
            for (char& ch : devName) {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            if (devName.find("IG_") == std::string::npos) continue;

            uint16_t vid = 0, pid = 0;
            if (parseHex4AfterTag(devName, "VID_", vid) && parseHex4AfterTag(devName, "PID_", pid)) {
                const auto pair = std::make_pair(vid, pid);
                if (std::find(m_xinputVidPids.begin(), m_xinputVidPids.end(), pair) == m_xinputVidPids.end()) {
                    m_xinputVidPids.push_back(pair);
                }
            }
        }
    }

    bool isWinmmSlotXInput(int slot) const {
        if (!m_fnJoyGetDevCapsA || m_xinputVidPids.empty()) return false;
        JOYCAPSA caps{};
        if (m_fnJoyGetDevCapsA(static_cast<UINT_PTR>(slot), &caps, sizeof(caps)) != 0) {
            return false;
        }
        const auto pair = std::make_pair(static_cast<uint16_t>(caps.wMid),
                                         static_cast<uint16_t>(caps.wPid));
        return std::find(m_xinputVidPids.begin(), m_xinputVidPids.end(), pair) != m_xinputVidPids.end();
    }

    void setXInputRumble(int slot, float lowMotor, float highMotor) {
        if (!m_fnSetState || slot < 0 || slot >= XINPUT_SLOTS) return;
        XInputVibrationRaw vib{};
        vib.wLeftMotorSpeed  = static_cast<WORD>(std::clamp(lowMotor,  0.0f, 1.0f) * 65535.0f);
        vib.wRightMotorSpeed = static_cast<WORD>(std::clamp(highMotor, 0.0f, 1.0f) * 65535.0f);
        m_fnSetState(static_cast<DWORD>(slot), &vib);
    }

    HMODULE          m_xinputLib        = nullptr;
    HMODULE          m_winmmLib         = nullptr;
    FnXInputGetState m_fnGetState       = nullptr;
    FnXInputSetState m_fnSetState       = nullptr;
    FnJoyGetPosEx    m_fnJoyGetPosEx    = nullptr;
    FnJoyGetDevCapsA m_fnJoyGetDevCapsA = nullptr;

    std::vector<std::pair<uint16_t, uint16_t>> m_xinputVidPids;
    bool  m_rawInputCacheValid = false;
    float m_rawInputCacheAge   = 0.0f;
#else
    void setXInputRumble(int, float, float) {}
#endif

    std::array<XInputHwState, XINPUT_SLOTS> m_xinputHw{};
    std::array<WinmmHwState,  WINMM_SLOTS>  m_winmmHw{};
    std::array<PadBinding,    MAX_GAMEPADS> m_padBindings{};
    int m_connectedCount = 0;
};
