#pragma once

// The Credits screen the Extras menu opens, run inside its state: Alpine Faction's credits from af_credits.toml and
// the game's own from credits.tbl, each in a panel that scrolls itself until the player scrolls it. The credits that
// roll at the end of the game stay stock.

void credits_menu_open();
// From the open until its exit animation is done.
bool credits_menu_is_active();
void credits_menu_do_frame(bool paused);
// Closes the screen without animating.
void credits_menu_release();
