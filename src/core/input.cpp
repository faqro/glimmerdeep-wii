#include "core/input.hpp"
#include "core/save.hpp"
#include <algorithm>
#include <cmath>
#include <ogc/pad.h>
#include <wiiuse/wpad.h>

InputManager g_input;
std::vector<LocalPlayerConfig> g_localCoopPlayers;
bool g_localCoopActive = false;

namespace {

constexpr float STICK_DEADZONE = 0.22f;
constexpr float AIM_DEADZONE = 0.25f;
constexpr float NAV_THRESHOLD = 0.55f;
constexpr float PI_F = 3.14159265f;

void joystickToVec(const joystick_t& js, float deadzone, float& outX, float& outY) {
    float mag = js.mag;
    if (mag < deadzone) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    if (mag > 1.0f) mag = 1.0f;
    float rad = js.ang * (PI_F / 180.0f);
    outX = std::sin(rad) * mag;
    outY = -std::cos(rad) * mag;
}

void gcStickToVec(s8 sx, s8 sy, float deadzone, float& outX, float& outY) {
    float fx = static_cast<float>(sx) / 90.0f;
    float fy = -static_cast<float>(sy) / 90.0f;
    float mag = std::hypot(fx, fy);
    if (mag < deadzone) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    if (mag > 1.0f) {
        fx /= mag;
        fy /= mag;
    }
    outX = fx;
    outY = fy;
}

} // namespace

void InputManager::init(int viewWidth) {
    WPAD_Init();
    PAD_Init();
    WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC_IR);
    for (int ch = 0; ch < 4; ++ch) WPAD_SetDataFormat(ch, WPAD_FMT_BTNS_ACC_IR);
    setVRes(viewWidth);
}

void InputManager::setVRes(int viewWidth) {
    viewW_ = viewWidth;
    WPAD_SetVRes(WPAD_CHAN_ALL, static_cast<u32>(viewWidth), 270);
    for (int ch = 0; ch < 4; ++ch) WPAD_SetVRes(ch, static_cast<u32>(viewWidth), 270);
}

bool InputManager::isWiimoteNunchukConnected(int ch) const {
    if (ch < 0 || ch >= 4) return false;
    u32 type = 0;
    if (WPAD_Probe(ch, &type) != WPAD_ERR_NONE) return false;
    return type == WPAD_EXP_NUNCHUK || type == WPAD_EXP_NONE;
}

bool InputManager::isClassicConnected(int ch) const {
    if (ch < 0 || ch >= 4) return false;
    u32 type = 0;
    if (WPAD_Probe(ch, &type) != WPAD_ERR_NONE) return false;
    return type == WPAD_EXP_CLASSIC;
}

bool InputManager::isGameCubeConnected(int ch) const {
    if (ch < 0 || ch >= 4) return false;
    return (PAD_ButtonsHeld(ch) != 0) || std::abs(PAD_StickX(ch)) > 12 || std::abs(PAD_StickY(ch)) > 12 ||
           std::abs(PAD_SubStickX(ch)) > 12 || std::abs(PAD_SubStickY(ch)) > 12 ||
           PAD_TriggerL(ch) > 10 || PAD_TriggerR(ch) > 10 ||
           (PAD_ScanPads() & (1u << ch)) != 0; // note: poll() caches state
}

uint32_t InputManager::rawJitter() const {
    uint32_t j = 0;
    for (int i = 0; i < 4; ++i) {
        const WPADData* wd = WPAD_Data(i);
        if (wd) {
            j ^= wd->btns_h;
            j ^= static_cast<uint32_t>(wd->ir.sx * 100.0f);
            j ^= static_cast<uint32_t>(wd->accel.x) << 8;
        }
        j ^= static_cast<uint32_t>(PAD_ButtonsHeld(i)) << 16;
    }
    return j;
}

void InputManager::poll(float deltaMs) {
    WPAD_ScanPads();
    PAD_ScanPads();

    for (int i = 0; i < 4; ++i) {
        prevGcL_[i] = currGcL_[i];
        prevGcR_[i] = currGcR_[i];
        currGcL_[i] = (PAD_ButtonsHeld(i) & PAD_TRIGGER_L) || PAD_TriggerL(i) > 128;
        currGcR_[i] = (PAD_ButtonsHeld(i) & PAD_TRIGGER_R) || PAD_TriggerR(i) > 128;
    }

    // Auto-detect active solo scheme based on recent input (or user preference)
    int pref = g_save.settings().preferredScheme;
    if (pref == 1) { activeScheme_ = WiiControlScheme::WiimoteNunchuk; activeChannel_ = 0; }
    else if (pref == 2) { activeScheme_ = WiiControlScheme::ClassicController; activeChannel_ = 0; }
    else if (pref == 3) { activeScheme_ = WiiControlScheme::GameCube; activeChannel_ = 0; }
    else {
        for (int ch = 0; ch < 4; ++ch) {
            u32 expType = WPAD_EXP_NONE;
            if (WPAD_Probe(ch, &expType) == WPAD_ERR_NONE) {
                const WPADData* wd = WPAD_Data(ch);
                if (wd && (wd->btns_d || wd->btns_h)) {
                    activeChannel_ = ch;
                    activeScheme_ = (expType == WPAD_EXP_CLASSIC)
                                        ? WiiControlScheme::ClassicController
                                        : WiiControlScheme::WiimoteNunchuk;
                    break;
                }
            }
            if (PAD_ButtonsDown(ch) || std::abs(PAD_StickX(ch)) > 28 || std::abs(PAD_SubStickX(ch)) > 28) {
                activeChannel_ = ch;
                activeScheme_ = WiiControlScheme::GameCube;
                break;
            }
        }
        // Fallback default if nothing pressed yet
        u32 exp0 = WPAD_EXP_NONE;
        if (WPAD_Probe(activeChannel_, &exp0) == WPAD_ERR_NONE) {
            if (exp0 == WPAD_EXP_CLASSIC) activeScheme_ = WiiControlScheme::ClassicController;
            else if (exp0 == WPAD_EXP_NUNCHUK) activeScheme_ = WiiControlScheme::WiimoteNunchuk;
        }
    }

    // Menu IR pointer (check channels 0..3, prefer channel 0)
    menu_ = MenuInputState{};
    for (int ch = 0; ch < 4; ++ch) {
        const WPADData* wd = WPAD_Data(ch);
        if (wd && (wd->ir.valid || wd->ir.smooth_valid)) {
            menu_.pointerValid = true;
            float ix = std::max(0.0f, std::min(static_cast<float>(viewW_ - 1), wd->ir.x));
            float iy = std::max(0.0f, std::min(269.0f, wd->ir.y));
            menu_.pointerX = ix;
            menu_.pointerY = iy;
            if (wd->btns_d & WPAD_BUTTON_A) menu_.pointerClick = true;
            break;
        }
    }

    // Menu directional navigation & buttons across all connected controllers
    NavDir rawNav = NavDir::None;
    for (int ch = 0; ch < 4; ++ch) {
        const WPADData* wd = WPAD_Data(ch);
        if (wd && wd->err == WPAD_ERR_NONE) {
            u32 bh = wd->btns_h;
            u32 bd = wd->btns_d;
            if (bh & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) rawNav = NavDir::Up;
            else if (bh & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) rawNav = NavDir::Down;
            else if (bh & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) rawNav = NavDir::Left;
            else if (bh & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) rawNav = NavDir::Right;

            if (rawNav == NavDir::None && wd->exp.type == WPAD_EXP_NUNCHUK) {
                float nx = 0, ny = 0;
                joystickToVec(wd->exp.nunchuk.js, NAV_THRESHOLD, nx, ny);
                if (ny < -NAV_THRESHOLD) rawNav = NavDir::Up;
                else if (ny > NAV_THRESHOLD) rawNav = NavDir::Down;
                else if (nx < -NAV_THRESHOLD) rawNav = NavDir::Left;
                else if (nx > NAV_THRESHOLD) rawNav = NavDir::Right;
            }
            if (rawNav == NavDir::None && wd->exp.type == WPAD_EXP_CLASSIC) {
                float cx = 0, cy = 0;
                joystickToVec(wd->exp.classic.ljs, NAV_THRESHOLD, cx, cy);
                if (cy < -NAV_THRESHOLD) rawNav = NavDir::Up;
                else if (cy > NAV_THRESHOLD) rawNav = NavDir::Down;
                else if (cx < -NAV_THRESHOLD) rawNav = NavDir::Left;
                else if (cx > NAV_THRESHOLD) rawNav = NavDir::Right;
            }

            if (bd & (WPAD_BUTTON_A | WPAD_BUTTON_2 | WPAD_CLASSIC_BUTTON_A)) menu_.select = true;
            if (bd & (WPAD_BUTTON_B | WPAD_BUTTON_1 | WPAD_CLASSIC_BUTTON_B)) menu_.back = true;
            if (bd & (WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_FULL_L | WPAD_CLASSIC_BUTTON_MINUS)) menu_.prevTab = true;
            if (bd & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_FULL_R | WPAD_CLASSIC_BUTTON_PLUS)) menu_.nextTab = true;
            if (bd & (WPAD_NUNCHUK_BUTTON_C | WPAD_CLASSIC_BUTTON_X)) menu_.openChat = true;
        }

        u16 gbh = PAD_ButtonsHeld(ch);
        u16 gbd = PAD_ButtonsDown(ch);
        if (rawNav == NavDir::None) {
            float gx = 0, gy = 0;
            gcStickToVec(PAD_StickX(ch), PAD_StickY(ch), NAV_THRESHOLD, gx, gy);
            if ((gbh & PAD_BUTTON_UP) || gy < -NAV_THRESHOLD) rawNav = NavDir::Up;
            else if ((gbh & PAD_BUTTON_DOWN) || gy > NAV_THRESHOLD) rawNav = NavDir::Down;
            else if ((gbh & PAD_BUTTON_LEFT) || gx < -NAV_THRESHOLD) rawNav = NavDir::Left;
            else if ((gbh & PAD_BUTTON_RIGHT) || gx > NAV_THRESHOLD) rawNav = NavDir::Right;
        }
        if (gbd & PAD_BUTTON_A) menu_.select = true;
        if (gbd & PAD_BUTTON_B) menu_.back = true;
        if (currGcL_[ch] && !prevGcL_[ch]) menu_.prevTab = true;
        if (currGcR_[ch] && !prevGcR_[ch]) menu_.nextTab = true;
        if (gbd & PAD_BUTTON_Y) menu_.openChat = true;
    }

    if (rawNav != NavDir::None) {
        if (rawNav != lastNav_) {
            lastNav_ = rawNav;
            navRepeatMs_ = 280.0f;
            menu_.nav = rawNav;
        } else {
            navRepeatMs_ -= deltaMs;
            if (navRepeatMs_ <= 0.0f) {
                navRepeatMs_ = 130.0f;
                menu_.nav = rawNav;
            }
        }
    } else {
        lastNav_ = NavDir::None;
        navRepeatMs_ = 0.0f;
    }
}

PlayerInputSample InputManager::samplePlayer(WiiControlScheme scheme, int channel) const {
    PlayerInputSample s;
    if (channel < 0 || channel >= 4) return s;

    if (scheme == WiiControlScheme::WiimoteNunchuk) {
        const WPADData* wd = WPAD_Data(channel);
        if (!wd || wd->err != WPAD_ERR_NONE) return s;
        u32 bd = wd->btns_d;
        u32 bh = wd->btns_h;

        // Movement: D-pad
        if (bh & WPAD_BUTTON_LEFT)  s.moveX -= 1.0f;
        if (bh & WPAD_BUTTON_RIGHT) s.moveX += 1.0f;
        if (bh & WPAD_BUTTON_UP)    s.moveY -= 1.0f;
        if (bh & WPAD_BUTTON_DOWN)  s.moveY += 1.0f;
        float mm = std::hypot(s.moveX, s.moveY);
        if (mm > 1.0f) { s.moveX /= mm; s.moveY /= mm; }

        // Aiming: Nunchuk joystick
        if (wd->exp.type == WPAD_EXP_NUNCHUK) {
            joystickToVec(wd->exp.nunchuk.js, AIM_DEADZONE, s.aimX, s.aimY);
            s.aimActive = (std::hypot(s.aimX, s.aimY) > 0.0f);
        }

        // Actions: Z attack, A interact, C drop, B dodge, +/- scroll inventory, 1 map, 2 pause
        s.attackDown   = (bd & WPAD_NUNCHUK_BUTTON_Z) != 0;
        s.attackHeld   = (bh & WPAD_NUNCHUK_BUTTON_Z) != 0;
        s.interactDown = (bd & WPAD_BUTTON_A) != 0;
        s.dropDown     = (bd & WPAD_NUNCHUK_BUTTON_C) != 0;
        s.dodgeDown    = (bd & WPAD_BUTTON_B) != 0;
        s.prevSlotDown = (bd & WPAD_BUTTON_MINUS) != 0;
        s.nextSlotDown = (bd & WPAD_BUTTON_PLUS) != 0;
        s.mapDown      = (bd & WPAD_BUTTON_1) != 0;
        s.pauseDown    = (bd & (WPAD_BUTTON_2 | WPAD_BUTTON_HOME)) != 0;
        return s;
    }

    if (scheme == WiiControlScheme::ClassicController) {
        const WPADData* wd = WPAD_Data(channel);
        if (!wd || wd->err != WPAD_ERR_NONE) return s;
        u32 bd = wd->btns_d;
        u32 bh = wd->btns_h;

        if (wd->exp.type == WPAD_EXP_CLASSIC) {
            joystickToVec(wd->exp.classic.ljs, STICK_DEADZONE, s.moveX, s.moveY);
            joystickToVec(wd->exp.classic.rjs, AIM_DEADZONE, s.aimX, s.aimY);
            s.aimActive = (std::hypot(s.aimX, s.aimY) > 0.0f);
        }
        // D-pad movement fallback if left stick is neutral (matches InputSystem.ts)
        if (s.moveX == 0.0f && s.moveY == 0.0f) {
            if (bh & WPAD_CLASSIC_BUTTON_LEFT)  s.moveX -= 1.0f;
            if (bh & WPAD_CLASSIC_BUTTON_RIGHT) s.moveX += 1.0f;
            if (bh & WPAD_CLASSIC_BUTTON_UP)    s.moveY -= 1.0f;
            if (bh & WPAD_CLASSIC_BUTTON_DOWN)  s.moveY += 1.0f;
            float mm = std::hypot(s.moveX, s.moveY);
            if (mm > 1.0f) { s.moveX /= mm; s.moveY /= mm; }
        }

        // Identical to Phaser twin_stick: RT=ZR / alt X=Y attack, LT=ZL secondary, A=B interact, B=A dodge, Y=X drop, LB=L prev, RB=R next, BACK=- map, START=+ pause
        s.attackDown    = (bd & (WPAD_CLASSIC_BUTTON_ZR | WPAD_CLASSIC_BUTTON_Y)) != 0;
        s.attackHeld    = (bh & (WPAD_CLASSIC_BUTTON_ZR | WPAD_CLASSIC_BUTTON_Y)) != 0;
        s.secondaryDown = (bd & WPAD_CLASSIC_BUTTON_ZL) != 0;
        s.interactDown  = (bd & WPAD_CLASSIC_BUTTON_B) != 0;
        s.dodgeDown     = (bd & WPAD_CLASSIC_BUTTON_A) != 0;
        s.dropDown      = (bd & WPAD_CLASSIC_BUTTON_X) != 0;
        s.prevSlotDown  = (bd & WPAD_CLASSIC_BUTTON_FULL_L) != 0;
        s.nextSlotDown  = (bd & WPAD_CLASSIC_BUTTON_FULL_R) != 0;
        s.mapDown       = (bd & WPAD_CLASSIC_BUTTON_MINUS) != 0;
        s.pauseDown     = (bd & (WPAD_CLASSIC_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_HOME)) != 0;
        return s;
    }

    // GameCube Controller
    {
        u16 bd = PAD_ButtonsDown(channel);
        u16 bh = PAD_ButtonsHeld(channel);
        gcStickToVec(PAD_StickX(channel), PAD_StickY(channel), STICK_DEADZONE, s.moveX, s.moveY);
        if (s.moveX == 0.0f && s.moveY == 0.0f) {
            if (bh & PAD_BUTTON_LEFT)  s.moveX -= 1.0f;
            if (bh & PAD_BUTTON_RIGHT) s.moveX += 1.0f;
            if (bh & PAD_BUTTON_UP)    s.moveY -= 1.0f;
            if (bh & PAD_BUTTON_DOWN)  s.moveY += 1.0f;
            float mm = std::hypot(s.moveX, s.moveY);
            if (mm > 1.0f) { s.moveX /= mm; s.moveY /= mm; }
        }
        gcStickToVec(PAD_SubStickX(channel), PAD_SubStickY(channel), AIM_DEADZONE, s.aimX, s.aimY);
        s.aimActive = (std::hypot(s.aimX, s.aimY) > 0.0f);

        // Twin-stick, attack=A, interact=B, dodge=Z, drop=X, map=Y, start=pause, L/R=scroll inventory
        s.attackDown   = (bd & PAD_BUTTON_A) != 0;
        s.attackHeld   = (bh & PAD_BUTTON_A) != 0;
        s.interactDown = (bd & PAD_BUTTON_B) != 0;
        s.dodgeDown    = (bd & PAD_TRIGGER_Z) != 0;
        s.dropDown     = (bd & PAD_BUTTON_X) != 0;
        s.mapDown      = (bd & PAD_BUTTON_Y) != 0;
        s.pauseDown    = (bd & PAD_BUTTON_START) != 0;
        s.prevSlotDown = currGcL_[channel] && !prevGcL_[channel];
        s.nextSlotDown = currGcR_[channel] && !prevGcR_[channel];
        return s;
    }
}

PlayerInputSample InputManager::sampleSoloPlayer() const {
    return samplePlayer(activeScheme_, activeChannel_);
}

InputManager::JoinCandidate InputManager::pollJoinCandidate(const std::vector<std::pair<WiiControlScheme, int>>& usedDevices) const {
    auto isUsed = [&](WiiControlScheme sc, int ch) {
        for (const auto& u : usedDevices) {
            if (u.second != ch) continue;
            // GameCube channel i is separate from Wiimote channel i
            bool uGc = (u.first == WiiControlScheme::GameCube);
            bool sGc = (sc == WiiControlScheme::GameCube);
            if (uGc == sGc) return true;
        }
        return false;
    };

    for (int ch = 0; ch < 4; ++ch) {
        u32 expType = WPAD_EXP_NONE;
        if (WPAD_Probe(ch, &expType) == WPAD_ERR_NONE) {
            const WPADData* wd = WPAD_Data(ch);
            if (wd && wd->btns_d) {
                WiiControlScheme sc = (expType == WPAD_EXP_CLASSIC)
                                          ? WiiControlScheme::ClassicController
                                          : WiiControlScheme::WiimoteNunchuk;
                if (!isUsed(sc, ch)) {
                    return { true, sc, ch };
                }
            }
        }
        if (PAD_ButtonsDown(ch) != 0) {
            if (!isUsed(WiiControlScheme::GameCube, ch)) {
                return { true, WiiControlScheme::GameCube, ch };
            }
        }
    }
    return {};
}

int InputManager::pollChannelHorizontalNav(WiiControlScheme scheme, int channel) const {
    int dir = 0;
    if (scheme == WiiControlScheme::GameCube) {
        float gx = 0, gy = 0;
        gcStickToVec(PAD_StickX(channel), PAD_StickY(channel), NAV_THRESHOLD, gx, gy);
        u16 gbh = PAD_ButtonsHeld(channel);
        if ((gbh & PAD_BUTTON_LEFT) || gx < -NAV_THRESHOLD) dir = -1;
        else if ((gbh & PAD_BUTTON_RIGHT) || gx > NAV_THRESHOLD) dir = 1;
        int idx = 4 + channel;
        int prev = lastHNav_[idx];
        const_cast<InputManager*>(this)->lastHNav_[idx] = dir;
        return (dir != 0 && prev == 0) ? dir : 0;
    } else {
        const WPADData* wd = WPAD_Data(channel);
        if (wd && wd->err == WPAD_ERR_NONE) {
            u32 bh = wd->btns_h;
            if (bh & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) dir = -1;
            else if (bh & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) dir = 1;
            else if (wd->exp.type == WPAD_EXP_NUNCHUK) {
                float nx = 0, ny = 0;
                joystickToVec(wd->exp.nunchuk.js, NAV_THRESHOLD, nx, ny);
                if (nx < -NAV_THRESHOLD) dir = -1;
                else if (nx > NAV_THRESHOLD) dir = 1;
            } else if (wd->exp.type == WPAD_EXP_CLASSIC) {
                float cx = 0, cy = 0;
                joystickToVec(wd->exp.classic.ljs, NAV_THRESHOLD, cx, cy);
                if (cx < -NAV_THRESHOLD) dir = -1;
                else if (cx > NAV_THRESHOLD) dir = 1;
            }
        }
        int prev = lastHNav_[channel];
        const_cast<InputManager*>(this)->lastHNav_[channel] = dir;
        return (dir != 0 && prev == 0) ? dir : 0;
    }
}

bool InputManager::pollChannelSwitchScheme(WiiControlScheme scheme, int channel) const {
    if (scheme == WiiControlScheme::GameCube) {
        return (PAD_ButtonsDown(channel) & (PAD_BUTTON_X | PAD_BUTTON_Y)) != 0;
    }
    const WPADData* wd = WPAD_Data(channel);
    if (!wd || wd->err != WPAD_ERR_NONE) return false;
    return (wd->btns_d & (WPAD_BUTTON_1 | WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_X | WPAD_CLASSIC_BUTTON_Y)) != 0;
}

bool InputManager::pollChannelStart(WiiControlScheme scheme, int channel) const {
    if (scheme == WiiControlScheme::GameCube) {
        return (PAD_ButtonsDown(channel) & PAD_BUTTON_START) != 0;
    }
    const WPADData* wd = WPAD_Data(channel);
    if (!wd || wd->err != WPAD_ERR_NONE) return false;
    return (wd->btns_d & (WPAD_BUTTON_2 | WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) != 0;
}

const char* InputManager::iconForAction(WiiControlScheme scheme, GameAction act) {
    if (scheme == WiiControlScheme::WiimoteNunchuk) {
        switch (act) {
            case GameAction::Attack:    return "wii_z";
            case GameAction::Secondary: return "wii_c";
            case GameAction::Dodge:     return "wii_b";
            case GameAction::Interact:  return "wii_a";
            case GameAction::Drop:      return "wii_c";
            case GameAction::PrevSlot:  return "wii_minus";
            case GameAction::NextSlot:  return "wii_plus";
            case GameAction::Map:       return "wii_1";
            case GameAction::Pause:     return "wii_2";
        }
    } else if (scheme == WiiControlScheme::ClassicController) {
        switch (act) {
            case GameAction::Attack:    return "cc_zr";
            case GameAction::Secondary: return "cc_zl";
            case GameAction::Dodge:     return "cc_a";
            case GameAction::Interact:  return "cc_b";
            case GameAction::Drop:      return "cc_x";
            case GameAction::PrevSlot:  return "cc_l";
            case GameAction::NextSlot:  return "cc_r";
            case GameAction::Map:       return "cc_minus";
            case GameAction::Pause:     return "cc_plus";
        }
    } else {
        switch (act) {
            case GameAction::Attack:    return "gc_a";
            case GameAction::Secondary: return "gc_z";
            case GameAction::Dodge:     return "gc_z";
            case GameAction::Interact:  return "gc_b";
            case GameAction::Drop:      return "gc_x";
            case GameAction::PrevSlot:  return "gc_l";
            case GameAction::NextSlot:  return "gc_r";
            case GameAction::Map:       return "gc_y";
            case GameAction::Pause:     return "gc_start";
        }
    }
    return "wii_a";
}

const char* InputManager::actionText(WiiControlScheme scheme, GameAction act) {
    if (scheme == WiiControlScheme::WiimoteNunchuk) {
        switch (act) {
            case GameAction::Attack:    return "Z";
            case GameAction::Secondary: return "C";
            case GameAction::Dodge:     return "B";
            case GameAction::Interact:  return "A";
            case GameAction::Drop:      return "C";
            case GameAction::PrevSlot:  return "-";
            case GameAction::NextSlot:  return "+";
            case GameAction::Map:       return "1";
            case GameAction::Pause:     return "2";
        }
    } else if (scheme == WiiControlScheme::ClassicController) {
        switch (act) {
            case GameAction::Attack:    return "ZR";
            case GameAction::Secondary: return "ZL";
            case GameAction::Dodge:     return "A";
            case GameAction::Interact:  return "B";
            case GameAction::Drop:      return "X";
            case GameAction::PrevSlot:  return "L";
            case GameAction::NextSlot:  return "R";
            case GameAction::Map:       return "-";
            case GameAction::Pause:     return "+";
        }
    } else {
        switch (act) {
            case GameAction::Attack:    return "A";
            case GameAction::Secondary: return "Z";
            case GameAction::Dodge:     return "Z";
            case GameAction::Interact:  return "B";
            case GameAction::Drop:      return "X";
            case GameAction::PrevSlot:  return "L";
            case GameAction::NextSlot:  return "R";
            case GameAction::Map:       return "Y";
            case GameAction::Pause:     return "START";
        }
    }
    return "A";
}

const char* InputManager::schemeLabel(WiiControlScheme scheme) {
    switch (scheme) {
        case WiiControlScheme::WiimoteNunchuk:    return "WM+NUN";
        case WiiControlScheme::ClassicController: return "CLASSIC";
        case WiiControlScheme::GameCube:          return "GAMECUBE";
    }
    return "WM+NUN";
}
