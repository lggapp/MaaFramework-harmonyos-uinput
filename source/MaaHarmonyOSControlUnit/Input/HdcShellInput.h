#pragma once

#include <chrono>
#include <optional>
#include <string>

#include "Common/Conf.h"
#include "General/HdcConnection.h"
#include "MaaFramework/MaaDef.h"

MAA_CTRL_UNIT_NS_BEGIN

// The device side only offers composite `uinput` commands, so touch and key
// primitives are accounted for here and committed as one command on the
// matching up event; see HdcShellInput.cpp for the commit rules.
class HdcShellInput
{
public:
    HdcShellInput(const HdcConnection& connection, MaaHarmonyOSInputMethod input_methods);

    MaaControllerFeature get_features() const;

    bool click(int x, int y);
    bool swipe(int x1, int y1, int x2, int y2, int duration);

    bool touch_down(int contact, int x, int y, int pressure);
    bool touch_move(int contact, int x, int y, int pressure);
    bool touch_up(int contact);

    bool click_key(int key);
    bool input_text(const std::string& text);

    bool key_down(int key);
    bool key_up(int key);

private:
    struct PendingTouch
    {
        int down_x = 0;
        int down_y = 0;
        int last_x = 0;
        int last_y = 0;
        bool moved = false;
        std::chrono::steady_clock::time_point down_at;
    };

    struct PendingKey
    {
        int key = 0;
        std::chrono::steady_clock::time_point down_at;
    };

    bool check_contact(int contact) const;
    bool run_ui_input(const std::string& command) const;

private:
    const HdcConnection& connection_;
    const MaaHarmonyOSInputMethod input_methods_;

    std::optional<PendingTouch> pending_touch_;
    std::optional<PendingKey> pending_key_;
};

MAA_CTRL_UNIT_NS_END
