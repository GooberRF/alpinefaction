#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <patch_common/CallHook.h>
#include <xlog/xlog.h>
#include "timed_out_rejoin.h"
#include "../misc/misc.h"
#include "../os/os.h"
#include "../rf/gameseq.h"
#include "../rf/multi.h"
#include "../rf/ui.h"

namespace
{

struct RejoinTarget
{
    rf::NetAddr addr;
    std::string password;
};

} // namespace

// A server refuses a join from an address it still has a player at (0x0047AE10), and drops that player only after its
// own 40 seconds without a packet (0x00529110). A quiet reliable socket sends just a keepalive every 10 seconds, so the
// server may have heard from us up to that much later than we from it: wait that out, and 2 seconds more.
static constexpr float REJOIN_WAIT_SEC = 12.f;
// What is left at least once a popup closes, so the rejoin neither surprises the player nor leaves no time to cancel.
static constexpr float REJOIN_MIN_NOTICE_SEC = 3.f;

static HighResTimer g_rejoin_timer{};
static std::optional<RejoinTarget> g_rejoin_target{};

// multi_check_socket_status stopping the session, as the reliable socket to the server is gone. A kick, a refused join
// and the player's own disconnect stop it elsewhere.
CallHook<void()> multi_check_socket_status_multi_stop_hook{
    0x0046E9AA,
    [] {
        multi_check_socket_status_multi_stop_hook.call_target();
        if (g_rejoin_target) {
            g_rejoin_timer.set_sec(REJOIN_WAIT_SEC);
        }
    },
};

// The legacy server list's status line.
CallHook<void __fastcall(rf::ui::Label*)> server_list_status_render_hook{
    0x0044DC89,
    [](rf::ui::Label* const label) FASTCALL_LAMBDA {
        if (timed_out_rejoin_pending()) {
            label->set_text(timed_out_rejoin_status().c_str(), rf::ui::medium_font_1);
        }
        server_list_status_render_hook.call_target(label);
    },
};

void timed_out_rejoin_on_join_request(const rf::NetAddr& addr, std::string password)
{
    timed_out_rejoin_cancel();
    g_rejoin_target = {addr, std::move(password)};
}

void timed_out_rejoin_cancel()
{
    g_rejoin_timer.invalidate();
}

bool timed_out_rejoin_pending()
{
    return g_rejoin_timer.valid();
}

std::string timed_out_rejoin_status()
{
    if (!timed_out_rejoin_pending()) {
        return {};
    }
    const int seconds = std::max(
        static_cast<int>(std::ceil(g_rejoin_timer.time_until_sec())),
        0
    );
    return std::format("Re-joining in {}s (Esc to cancel)", seconds);
}

void timed_out_rejoin_do_frame(bool held)
{
    if (!timed_out_rejoin_pending()) {
    } else if (held) {
        if (g_rejoin_timer.time_until_sec() < REJOIN_MIN_NOTICE_SEC) {
            g_rejoin_timer.set_sec(REJOIN_MIN_NOTICE_SEC);
        }
    } else if (!g_rejoin_timer.elapsed() || rf::gameseq_get_pending_state() != rf::GS_NONE) {
    } else {
        timed_out_rejoin_cancel();
        // Taken out first, as the join request stores its target anew.
        if (const std::optional<RejoinTarget> target = std::exchange(g_rejoin_target, {})) {
            xlog::info("Rejoining {} after a time-out", target->addr);
            multi_join_game(target->addr, target->password);
        }
    }
}

void timed_out_rejoin_apply_patch()
{
    multi_check_socket_status_multi_stop_hook.install();
    server_list_status_render_hook.install();
}
