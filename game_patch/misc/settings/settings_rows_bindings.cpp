#include "settings_rows.h"

namespace
{

const SettingRow rows[] = {
    {
        .id = "bindings",
        .key = "Bind",
        .label = "Key bindings",
        .tooltip = "Assign keys, mouse and controller buttons to actions.",
        .category = Cat::Bindings,
        .widget = Wid::Keybind,
        .access = AccNone{},
        .flags = SF_BESPOKE_INI | SF_NEEDS_LOCAL_PLAYER,
    },
};

} // namespace

std::span<const SettingRow> settings_rows_bindings()
{
    return {rows, std::size(rows)};
}
