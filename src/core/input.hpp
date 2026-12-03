#pragma once
#include "core/types.hpp"
#include <cstdint>
#include <vector>

enum class NavDir : uint8_t { None = 0, Up, Down, Left, Right };

enum class GameAction : uint8_t {
    Attack = 0,
    Secondary,
    Dodge,
    Interact,
    Drop,
    PrevSlot,
    NextSlot,
    Map,
    Pause
};

struct PlayerInputSample {
    float moveX = 0.0f;
    float moveY = 0.0f;
    float aimX = 0.0f;
    float aimY = 0.0f;
    bool aimActive = false;

    bool attackDown = false;
    bool attackHeld = false;
    bool secondaryDown = false;
    bool dodgeDown = false;
    bool interactDown = false;
    bool dropDown = false;
    bool prevSlotDown = false;
    bool nextSlotDown = false;
    bool mapDown = false;
    bool pauseDown = false;
};

struct MenuInputState {
    bool pointerValid = false;
    float pointerX = 180.0f;
    float pointerY = 135.0f;
    bool pointerClick = false; // A on Wiimote while IR valid

    NavDir nav = NavDir::None;
    bool select = false;
    bool back = false;
    bool prevTab = false;
    bool nextTab = false;
    bool openChat = false;
};

class InputManager {
public:
    void init(int viewWidth);
    void setVRes(int viewWidth);
    void poll(float deltaMs);

    const MenuInputState& menu() const { return menu_; }

    // Active scheme for solo/online co-op (auto-detected or overridden by settings)
    WiiControlScheme activeScheme() const { return activeScheme_; }
    int activeDeviceChannel() const { return activeChannel_; }

    PlayerInputSample samplePlayer(WiiControlScheme scheme, int channel) const;
    PlayerInputSample sampleSoloPlayer() const;

    // For Local Co-op party menu: detect any controller pressing a join button not already claimed
    struct JoinCandidate {
        bool found = false;
        WiiControlScheme scheme = WiiControlScheme::WiimoteNunchuk;
        int channel = 0;
    };
    JoinCandidate pollJoinCandidate(const std::vector<std::pair<WiiControlScheme, int>>& usedDevices) const;

    // Horizontal nav for local co-op card skin cycling
    int pollChannelHorizontalNav(WiiControlScheme scheme, int channel) const;
    bool pollChannelSwitchScheme(WiiControlScheme scheme, int channel) const;
    bool pollChannelStart(WiiControlScheme scheme, int channel) const;

    bool isWiimoteNunchukConnected(int ch) const;
    bool isClassicConnected(int ch) const;
    bool isGameCubeConnected(int ch) const;

    // Control icon texture key for a given scheme + action
    static const char* iconForAction(WiiControlScheme scheme, GameAction act);
    static const char* actionText(WiiControlScheme scheme, GameAction act);
    static const char* schemeLabel(WiiControlScheme scheme);

    uint32_t rawJitter() const;

private:
    int viewW_ = 360;
    MenuInputState menu_;
    WiiControlScheme activeScheme_ = WiiControlScheme::WiimoteNunchuk;
    int activeChannel_ = 0;

    NavDir lastNav_ = NavDir::None;
    float navRepeatMs_ = 0.0f;

    // Track previous analog L/R triggers for GameCube edge detection
    bool prevGcL_[4] = {};
    bool prevGcR_[4] = {};
    bool currGcL_[4] = {};
    bool currGcR_[4] = {};

    // Horizontal nav edge tracking per channel (0..3 WPAD, 4..7 PAD)
    int lastHNav_[8] = {};
};

extern InputManager g_input;
extern std::vector<LocalPlayerConfig> g_localCoopPlayers;
extern bool g_localCoopActive;
