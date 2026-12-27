#pragma once

#include <string>

namespace rf
{
    struct NetAddr;
}

// One automatic try at rejoining a server whose connection timed out, counted down in the server list, where the
// player can cancel it.

// Any join request going out: the server a later time-out rejoins. It replaces a rejoin still counting down.
void timed_out_rejoin_on_join_request(const rf::NetAddr& addr, std::string password);
void timed_out_rejoin_cancel();
bool timed_out_rejoin_pending();
// The countdown's text for the server list, empty with no rejoin pending.
std::string timed_out_rejoin_status();
// Once a frame in the server list's state. `held`: a popup is up or a join is under way, which the rejoin waits out.
void timed_out_rejoin_do_frame(bool held);

void timed_out_rejoin_apply_patch();
