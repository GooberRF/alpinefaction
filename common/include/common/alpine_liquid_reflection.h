#pragma once

// Liquid reflection setting (RFL chunk 0x0AFBAE11), shared by RED and the game: whether the liquid of a Liquid Room
// room effect reflects its surroundings.

#include <cstdint>

namespace alpine_liquid_reflection
{

inline constexpr uint32_t chunk_id = 0x0AFBAE11u;

inline constexpr uint32_t max_records = 65536;

// Append-only on the wire.
enum class Mode : uint8_t
{
    by_type = 0, // water and acid reflect, lava doesn't
    on = 1,
    off = 2,
};

// Only effects with a mode other than by_type have one. In a group file, effect_uid is the effect's place among the
// file's room effects and room_uid is -1.
struct Record
{
    int32_t effect_uid = -1;
    int32_t room_uid = -1; // the room that has the effect's liquid, -1 for none
    Mode mode = Mode::by_type;
};
inline constexpr int record_size = 9;

// Writer provides write<T>(T), as each DLL's rf::File does.
template<class Writer>
void write_record(Writer& w, const Record& rec)
{
    w.template write<int32_t>(rec.effect_uid);
    w.template write<int32_t>(rec.room_uid);
    w.template write<uint8_t>(static_cast<uint8_t>(rec.mode));
}

// Reader provides read(T&), as RflChunkReader does. False on a truncated record. An unknown mode reads as by_type.
template<class Reader>
bool read_record(Reader& r, Record& rec)
{
    uint8_t mode = 0;
    if (!(r.read(rec.effect_uid) && r.read(rec.room_uid) && r.read(mode))) {
        return false;
    }
    rec.mode = mode <= static_cast<uint8_t>(Mode::off) ? static_cast<Mode>(mode) : Mode::by_type;
    return true;
}

// False on a damaged chunk; the records before the damage were already handed on.
template<class Reader, class OnRecord>
bool read_records(Reader& r, OnRecord&& on_record)
{
    uint32_t count = 0;
    if (!r.read(count) || count > max_records) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        Record rec;
        if (!read_record(r, rec)) {
            return false;
        }
        on_record(rec);
    }
    return true;
}

} // namespace alpine_liquid_reflection
