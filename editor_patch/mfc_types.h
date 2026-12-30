#pragma once

#include <windows.h>
#include <commdlg.h>
#include <patch_common/MemUtils.h>
#include <mbstring.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <common/terrain/alpine_terrain.h>
#include <common/alpine_ambience_region.h>
#include <common/alpine_dir_light.h>
#include <common/alpine_reflection_probe.h>
#include <common/alpine_waypoint_helper.h>
#include <common/rope_curve.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

// Alpine's dialog templates carry no DS_CENTER, so a modal opens at its owner's top left unless it
// is placed in WM_INITDIALOG.
inline void alpine_center_dialog_on_owner(HWND hdlg)
{
    HWND owner = GetWindow(hdlg, GW_OWNER);
    if (!owner) {
        owner = GetDesktopWindow();
    }
    RECT owner_rect;
    RECT dlg_rect;
    if (!owner || !GetWindowRect(owner, &owner_rect) || !GetWindowRect(hdlg, &dlg_rect)) {
        return;
    }
    const int width = dlg_rect.right - dlg_rect.left;
    const int height = dlg_rect.bottom - dlg_rect.top;
    int x = static_cast<int>(owner_rect.left) + ((owner_rect.right - owner_rect.left) - width) / 2;
    int y = static_cast<int>(owner_rect.top) + ((owner_rect.bottom - owner_rect.top) - height) / 2;

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoA(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &info)) {
        const int left = static_cast<int>(info.rcWork.left);
        const int top = static_cast<int>(info.rcWork.top);
        x = std::clamp(x, left, std::max(left, static_cast<int>(info.rcWork.right) - width));
        y = std::clamp(y, top, std::max(top, static_cast<int>(info.rcWork.bottom) - height));
    }
    SetWindowPos(hdlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

struct CWnd_mbrs
{
    char padding1[0x18];
    HWND m_hWnd; // window handle
    char padding2[0x1C];
};
static_assert(sizeof(CWnd_mbrs) == 0x38, "CWnd_mbrs size mismatch!");

struct CWnd
{
    int _vft;
    CWnd_mbrs _d;

    int DedMessageBox(LPCSTR lpText, LPCSTR lpCaption, UINT uType)
    {
        return AddrCaller{0x00531BBA}.this_call<int>(this, lpText, lpCaption, uType);
    }
};
static_assert(sizeof(CWnd) == 0x3C, "CWnd size mismatch!");

struct CComboBox : public CWnd
{
    int AddString(const char* lpszString)
    {
        return static_cast<int>(SendMessageA(this->_d.m_hWnd, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lpszString)));
    }

    int GetCurSel()
    {
        return static_cast<int>(SendMessageA(this->_d.m_hWnd, CB_GETCURSEL, 0, 0));
    }

    void SetCurSel(int index)
    {
        SendMessageA(this->_d.m_hWnd, CB_SETCURSEL, index, 0);
    }
};

struct CDataExchange
{
	BOOL m_bSaveAndValidate;
	CWnd* m_pDlgWnd;
	HWND m_hWndLastControl;
	BOOL m_bEditLastControl;
};

struct CString
{
    char* m_pchData;

    CString() : m_pchData(nullptr) {}

    CString(const char* s)
    {
        assign(s);
    }

    ~CString()
    {
        delete[] m_pchData;
    }

    void assign(const char* s)
    {
        delete[] m_pchData;
        if (s) {
            size_t len = strlen(s) + 1;
            m_pchData = new char[len];
            strcpy(m_pchData, s);
        }
        else {
            m_pchData = nullptr;
        }
    }

    bool empty() const
    {
        return m_pchData == nullptr || m_pchData[0] == '\0';
    }

    const char* c_str() const
    {
        return m_pchData ? m_pchData : "";
    }

    CString& operator=(const char* Dst)
    {
        static AddrCaller operatorCaller{0x0052FBDC};
        operatorCaller.this_call<void>(this, Dst);
        return *this;
    }

    operator const char*() const
    {
        return m_pchData ? m_pchData : "";
    }

    void* GetBuffer(int bufferSize)
    {
        // Allocate a new buffer
        delete[] m_pchData;
        m_pchData = new char[bufferSize + 1];
        return m_pchData;
    }

    void ReleaseBuffer(int newLength)
    {
        if (newLength == -1) {
            newLength = strlen(m_pchData);
        }
        m_pchData[newLength] = '\0';
    }
};

inline HWND WndToHandle(CWnd* wnd)
{
    return struct_field_ref<HWND>(wnd, 4 + 0x18);
}

// Note object IDs in editor are different from game
enum class DedObjectType : int
{
    DED_CLUTTER = 0x0,
    DED_ENTITY = 0x1,
    DED_ITEM = 0x2,
    DED_RESPAWN_POINT = 0x3,
    DED_TRIGGER = 0x4,
    DED_AMBIENT_SOUND = 0x5,
    DED_LIGHT = 0x7,
    DED_GEO_REGION = 0x8,
    DED_NAV_POINT = 0x9,
    DED_EVENT = 0xA,
    DED_CUTSCENE_CAMERA = 0xB,
    DED_CUTSCENE_PATH_NODE = 0xC,
    DED_PARTICLE_EMITTER = 0xD,
    DED_GAS_REGION = 0xE,
    DED_ROOM_EFFECT = 0xF,
    DED_EAX_EFFECT = 0x10,
    DED_CLIMBING_REGION = 0x11,
    DED_DECAL = 0x12,
    DED_BOLT_EMITTER = 0x13,
    DED_TARGET = 0x14,
    DED_KEYFRAME = 0x15,
    DED_PUSH_REGION = 0x16,
    DED_MESH = 0x17,   // Alpine 1.3
    DED_NOTE = 0x18,   // Alpine 1.3
    DED_CORONA = 0x19, // Alpine 1.3
    DED_BAG = 0x1A,    // Alpine 1.4
    DED_WEATHER_REGION = 0x1B, // Alpine 1.4
    DED_VEHICLE_FACTORY = 0x1C, // Alpine 1.5
    DED_PROJECTION_CAMERA = 0x1D, // Alpine 1.5
    DED_ROPE_EMITTER = 0x1E, // Alpine 1.5
    DED_TERRAIN = 0x1F, // Alpine 1.5
    DED_DIRECTIONAL_LIGHT = 0x20, // Alpine 1.5
    DED_SUN_ARROW = 0x21, // editor-only viewport handle for the level sun, never serialized
    DED_WAYPOINT_HELPER = 0x22, // Alpine 1.5
    DED_AMBIENCE_REGION = 0x23, // Alpine 1.5
    DED_REFLECTION_PROBE = 0x24, // Alpine 1.6
};

struct Vector3
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vector3() = default;
    Vector3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    Vector3 operator+(const Vector3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vector3 operator-(const Vector3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vector3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
static_assert(sizeof(Vector3) == 0xC, "Vector3 size mismatch!");

inline bool operator==(const Vector3& a, const Vector3& b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

inline float dot(const Vector3& a, const Vector3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vector3 cross(const Vector3& a, const Vector3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline float length(const Vector3& a)
{
    return std::sqrt(dot(a, a));
}

inline bool is_finite(const Vector3& a)
{
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}

// Zero for a vector too short to have a direction.
inline Vector3 normalized(const Vector3& a)
{
    const float len = length(a);
    return len > 1e-12f && std::isfinite(len) ? a * (1.0f / len) : Vector3{};
}

struct Matrix3
{
    Vector3 rvec;
    Vector3 uvec;
    Vector3 fvec;

    Matrix3() = default;
    Matrix3(const Vector3& r, const Vector3& u, const Vector3& f) : rvec(r), uvec(u), fvec(f) {}

    // Matrix * vector (column multiply)
    Vector3 operator*(const Vector3& v) const {
        return {
            rvec.x * v.x + uvec.x * v.y + fvec.x * v.z,
            rvec.y * v.x + uvec.y * v.y + fvec.y * v.z,
            rvec.z * v.x + uvec.z * v.y + fvec.z * v.z,
        };
    }

    // Matrix * matrix
    Matrix3 operator*(const Matrix3& b) const {
        return {*this * b.rvec, *this * b.uvec, *this * b.fvec};
    }
};
static_assert(sizeof(Matrix3) == 0x24, "Matrix3 size mismatch!");

// Newell's method: along the polygon's normal, twice its area long
inline Vector3 newell_normal(std::span<const Vector3> points)
{
    Vector3 n{0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < points.size(); ++i) {
        const Vector3& a = points[i];
        const Vector3& b = points[(i + 1) % points.size()];
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
    }
    return n;
}

inline Vector3 centroid(std::span<const Vector3> points)
{
    Vector3 sum{0.0f, 0.0f, 0.0f};
    for (const Vector3& p : points) {
        sum = sum + p;
    }
    return points.empty() ? sum : sum * (1.0f / static_cast<float>(points.size()));
}

// A unit vector square to a
inline Vector3 any_perpendicular(const Vector3& a)
{
    return normalized(cross(a, std::abs(a.x) < 0.9f ? Vector3{1.0f, 0.0f, 0.0f} : Vector3{0.0f, 1.0f, 0.0f}));
}

// v turned the shortest way that takes unit `from` onto unit `to` (Rodrigues); not for opposite ones
inline Vector3 rotate_between(const Vector3& from, const Vector3& to, const Vector3& v)
{
    const float c = dot(from, to);
    if (c > 1.0f - 1e-6f) return v;
    const Vector3 axis = cross(from, to);
    return v * c + cross(axis, v) + axis * (dot(axis, v) / (1.0f + c));
}

inline constexpr float two_pi = 2.0f * std::numbers::pi_v<float>;

inline const Matrix3 identity_orient{{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};

enum class PlaneSide
{
    front = 1,
    on = 2,
    behind = 3,
};

struct Plane
{
    Vector3 normal;
    float dist = 0.0f;

    Plane() = default;
    Plane(const Vector3& n, float d) : normal(n), dist(d) {}

    // FUN_0048a790, within RED's on-plane distance (float 1e-4, on the x87)
    PlaneSide side_of(const Vector3& point) const
    {
        return static_cast<PlaneSide>(AddrCaller{0x0048a790}.c_call<int>(&point, this));
    }
};
static_assert(sizeof(Plane) == 0x10, "Plane size mismatch!");

template<typename T>
struct VArray
{
    int size;
    int capacity;
    T* data_ptr;

    T& operator[](size_t index)
    {
        if (index >= static_cast<size_t>(size)) {
            throw std::out_of_range("Index out of range");
        }
        return data_ptr[index];
    }

    const T& operator[](size_t index) const
    {
        if (index >= static_cast<size_t>(size)) {
            throw std::out_of_range("Index out of range");
        }
        return data_ptr[index];
    }

    int get_size() const
    {
        return size;
    }

    int get_capacity() const
    {
        return capacity;
    }

    int add_if_not_exists_raw(void* value)
    {
        return AddrCaller{0x004127E0}.this_call<int>(this, value);
    }

    int add_if_not_exists_int(int value)
    {
        return add_if_not_exists_raw(reinterpret_cast<void*>(value));
    }

    void remove_at(int index)
    {
        if (index < 0 || index >= size) return;
        for (int i = index; i < size - 1; i++) {
            data_ptr[i] = data_ptr[i + 1];
        }
        size--;
    }

    // Add element (delegates to stock add-if-not-exists, works for pointers and ints)
    void add(T value)
    {
        add_if_not_exists_raw(reinterpret_cast<void*>(value));
    }

    // FUN_00491020: unconditional append (always adds, no dedup check)
    void push_back(T value)
    {
        AddrCaller{0x00491020}.this_call(this, value);
    }

    // Remove first occurrence of value
    void remove_by_value(T value)
    {
        for (int i = 0; i < size; i++) {
            if (data_ptr[i] == value) {
                remove_at(i);
                return;
            }
        }
    }
};
static_assert(sizeof(VArray<int>) == 0xC, "VArray size mismatch!");

struct VString
{
    int max_len; // Maximum length of the string
    char* buf;   // Pointer to the character buffer

    // Default constructor: initializes an empty string
    VString() : max_len(0), buf(nullptr) {}

    // Original "assign" function that copies another VString
    VString& assign(const VString& other)
    {
        static AddrCaller assignCaller{0x004B6DB0}; // Address of String::assign
        assignCaller.this_call<int>(this, &other);
        return *this;
    }

    // Original "assign_0" function that assigns a const char*
    VString& assign_0(const char* str)
    {
        static AddrCaller assign0Caller{0x004B6E10}; // Address of String::assign_0
        assign0Caller.this_call<int>(this, str);
        return *this;
    }

    // Original "cstr" function to get the buffer as a C-style string
    const char* cstr()
    {
        static AddrCaller cstrCaller{0x004B6810};
        return cstrCaller.this_call<const char*>(this);
    }

    // Fallback method to access the string as a C-style string
    const char* c_str() const
    {
        return buf ? buf : "";
    }

    // Free the buffer using the stock allocator
    void free()
    {
        AddrCaller{0x004B6710}.this_call(this);
    }

    // Check if the string is empty
    bool empty() const
    {
        return buf == nullptr || buf[0] == '\0';
    }

    // Prevent copy semantics to avoid double deletion
    VString(const VString&) = delete;
    VString& operator=(const VString&) = delete;

    // Allow move semantics
    VString(VString&& other) noexcept : max_len(other.max_len), buf(other.buf)
    {
        other.max_len = 0;
        other.buf = nullptr;
    }
};
static_assert(sizeof(VString) == 0x8, "VString size mismatch!");

struct Color
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;

    // default
    Color() : r(0), g(0), b(0), a(255) {}

    // constructor
    Color(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha = 255) : r(red), g(green), b(blue), a(alpha) {}
};
static_assert(sizeof(Color) == 0x4, "Color size mismatch!");

// Stock DedObject vtable (used by all object types in the editor)
static constexpr uintptr_t ded_object_vtbl_addr = 0x55712C;

struct DedObject
{
    void* vtbl;
    VString class_mesh_filename; // clutter, entity and item: the class template's mesh file (copied by 0x00452680)
    void* vmesh;
    int field_10;
    Vector3 pos;
    Matrix3 orient;
    VString script_name;
    int uid;
    VString class_name;
    bool hidden_in_editor;
    char padding1[3];
    DedObjectType type;
    Vector3 field_60;
    Vector3 field_6C;
    char listed_in_tree; // class templates: the object tree (0x00443610) lists the class
    char padding2[3];
    VArray<int> links;
    VArray<std::string> field_88;
};
static_assert(sizeof(DedObject) == 0x94, "DedObject size mismatch!");
static_assert(offsetof(DedObject, class_mesh_filename) == 0x04);
static_assert(offsetof(DedObject, pos) == 0x14);
static_assert(offsetof(DedObject, type) == 0x5C);
static_assert(offsetof(DedObject, listed_in_tree) == 0x78);


// Constructor FUN_00452770
struct DedKeyframe : DedObject
{
    bool active;              // +0x94 set by the constructor; a clear one is neither drawn nor saved
    char padding_95[3];
    float pause_time;         // +0x98
    float depart_travel_time; // +0x9C
    float return_travel_time; // +0xA0
    float accel_time;         // +0xA4
    float decel_time;         // +0xA8
    int event_uid;            // +0xAC
    int item_uids[2];         // +0xB0
    float rotation_degrees;   // +0xB8
};
static_assert(sizeof(DedKeyframe) == 0xBC, "DedKeyframe size mismatch");
static_assert(offsetof(DedKeyframe, active) == 0x94);
static_assert(offsetof(DedKeyframe, depart_travel_time) == 0x9C);
static_assert(offsetof(DedKeyframe, rotation_degrees) == 0xB8);

struct DedEvent : DedObject
{
    //DedObject baseclass_0;
    int event_type;
    float delay;
    Color color;
    int int1;
    int int2;
    float float1;
    float float2;
    bool bool1;
    bool bool2;
    char padding[2];
    VString str1;
    VString str2;
};
static_assert(sizeof(DedEvent) == 0xC4, "DedEvent size mismatch");

// Partial; the viewport emitter (0x00455030) plays `sound_filename` by name.
struct DedAmbientSound : DedObject
{
    VString sound_filename; // 0x94
};
static_assert(offsetof(DedAmbientSound, sound_filename) == 0x94);

struct DedItem : DedObject
{
    int count;          // 0x94
    int respawn_time_s; // 0x98
    int unk_9C;

    static DedItem* create()
    {
        auto* item = static_cast<DedItem*>(AddrCaller{0x0052ee74}.c_call<void*>(sizeof(DedItem)));
        if (!item) return nullptr;
        return AddrCaller{0x00452640}.this_call<DedItem*>(item);
    }
};
static_assert(offsetof(DedItem, count) == 0x94);
static_assert(sizeof(DedItem) == 0xA0);

struct DedClutter : DedObject
{
    char pad_94[0xB8 - 0x94];
    char skin_block[0x28]; // 0xB8 — includes the skin count at 0xDC; the stock ctor (0x0044D9F0) leaves it unset
};
static_assert(offsetof(DedClutter, skin_block) == 0xB8);

// Partial
struct DedEntity : DedObject
{
    char pad_94[0x6B0 - 0x94];
    int num_skins; // 0x6B0
};
static_assert(offsetof(DedEntity, num_skins) == 0x6B0);

struct DedRoomEffect : DedObject
{
    int effect_type;                   // 0x94 — 2 = Liquid Room, 3 = Ambient Light
    uint32_t ambient_color;            // 0x98 — ambient color for effect_type 3
    char pad_9C[0xA8 - 0x9C];
    VString liquid_bitmap;             // 0xA8 — liquid surface texture filename
    char pad_B0[0xD4 - 0xB0];
};
static_assert(sizeof(DedRoomEffect) == 0xD4, "DedRoomEffect size mismatch");

enum class GeoRegionShape : int
{
    sphere = 2,
    box = 4,
};

// Partial; field use from the geo region reader/writer FUN_00454340
struct DedGeoRegion : DedObject
{
    GeoRegionShape shape;              // 0x94
    float radius;                      // 0x98 — sphere only
    float height;                      // 0x9C — box only, full size
    float width;                       // 0xA0
    float depth;                       // 0xA4
};
static_assert(offsetof(DedGeoRegion, shape) == 0x94);
static_assert(sizeof(GeoRegionShape) == sizeof(int));
static_assert(offsetof(DedGeoRegion, radius) == 0x98);
static_assert(offsetof(DedGeoRegion, height) == 0x9C);
static_assert(offsetof(DedGeoRegion, width) == 0xA0);
static_assert(offsetof(DedGeoRegion, depth) == 0xA4);

// Partial. The ctor (0x0044EC20) takes `emitter` from the 128-slot pool (0x00481E10), NULL when it is full.
struct DedParticleEmitter : DedObject
{
    void* emitter; // 0x94
};
static_assert(offsetof(DedParticleEmitter, emitter) == 0x94);

enum class GasRegionShape : int
{
    sphere = 1,
    box = 2,
};

// Partial. The ctor (0x00451AC0) leaves `region` NULL; add_object's 0x004154B0 creates it for a sphere or box
// shape (0x004C6970 / 0x004C6A10). Box sizes are full size along the object's own axes, as the viewport draws them
// (0x00421120): width x, height y, depth z.
struct DedGasRegion : DedObject
{
    void* region;         // 0x94
    GasRegionShape shape; // 0x98
    float radius;         // 0x9C
    float height;         // 0xA0
    float width;          // 0xA4
    float depth;          // 0xA8

    // FUN_00451d00: copies the sizes into `region`, which must exist
    void sync_region_sizes()
    {
        AddrCaller{0x00451D00}.this_call(this, radius, height, width, depth);
    }
};
static_assert(offsetof(DedGasRegion, region) == 0x94);
static_assert(offsetof(DedGasRegion, shape) == 0x98);
static_assert(offsetof(DedGasRegion, radius) == 0x9C);
static_assert(offsetof(DedGasRegion, height) == 0xA0);
static_assert(offsetof(DedGasRegion, width) == 0xA4);
static_assert(offsetof(DedGasRegion, depth) == 0xA8);

// Partial; sizes as the viewport draws them (0x004208C0).
struct DedTrigger : DedObject
{
    int is_box;   // 0x94  0 sphere, 1 box
    float radius; // 0x98
    float height; // 0x9C
    float width;  // 0xA0
    float depth;  // 0xA4
};
static_assert(offsetof(DedTrigger, is_box) == 0x94);
static_assert(offsetof(DedTrigger, radius) == 0x98);
static_assert(offsetof(DedTrigger, height) == 0x9C);
static_assert(offsetof(DedTrigger, width) == 0xA0);
static_assert(offsetof(DedTrigger, depth) == 0xA4);

// Partial; always a box, sizes as the viewport draws them (0x00421450).
struct DedClimbingRegion : DedObject
{
    int climb_type; // 0x94  1 ladder, 2 chain fence
    float height;   // 0x98
    float width;    // 0x9C
    float depth;    // 0xA0
};
static_assert(offsetof(DedClimbingRegion, climb_type) == 0x94);
static_assert(offsetof(DedClimbingRegion, height) == 0x98);
static_assert(offsetof(DedClimbingRegion, width) == 0x9C);
static_assert(offsetof(DedClimbingRegion, depth) == 0xA0);

enum class PushRegionShape : int
{
    sphere = 1,
    axis_aligned_box = 2, // drawn and applied with world axes whatever the orient
    oriented_box = 3,
};

// Partial; sizes as the viewport draws them (0x004216B0).
struct DedPushRegion : DedObject
{
    PushRegionShape shape; // 0x94
    float radius;          // 0x98
    float height;          // 0x9C
    float width;           // 0xA0
    float depth;           // 0xA4
};
static_assert(offsetof(DedPushRegion, shape) == 0x94);
static_assert(offsetof(DedPushRegion, radius) == 0x98);
static_assert(offsetof(DedPushRegion, height) == 0x9C);
static_assert(offsetof(DedPushRegion, width) == 0xA0);
static_assert(offsetof(DedPushRegion, depth) == 0xA4);

// Per-slot texture override for editor mesh objects
struct EditorTextureOverride {
    uint8_t slot;
    std::string filename;
};

// Clutter behavior properties for mesh objects (applied when is_clutter is true)
struct MeshClutterProps {
    bool is_clutter = false;
    float life = -1.0f;            // hit points (-1 = invulnerable)
    std::string debris_filename;   // debris mesh (.v3m) spawned on destruction
    std::string explosion_vclip;   // explosion vclip name
    float explosion_radius = 1.0f; // explosion visual radius
    float debris_velocity = 10.0f; // debris fragment velocity
    std::string corpse_filename;       // mesh to swap to on death (empty = remove on death)
    std::string corpse_state_anim;     // state anim for corpse mesh (v3c only)
    uint8_t corpse_collision = 2;      // corpse collision mode: 0=None, 1=Only Weapons, 2=All
    int8_t corpse_material = -1;       // corpse material: -1=Automatic (inherit from base), 0-9=specific material
    float damage_type_factors[11] = {1,1,1,1,1,1,1,1,1,1,1}; // per-damage-type multipliers
};

struct DedMesh : DedObject
{
    VString mesh_filename;          // .v3m / .v3c / .vfx path
    VString state_anim;             // animation name (for .v3c skeletal meshes)
    uint8_t collision_mode;         // 0=None, 1=Only Weapons, 2=All, 3=Brush
    bool vmesh_load_failed;         // true if vmesh load was attempted and failed
    char padding_mesh[2];
    std::vector<EditorTextureOverride> texture_overrides;
    bool simulate_in_editor = false;   // v3c only: play animation continuously instead of freezing frame 0
    int material = 0;                  // material type for impact sounds (0=default, applies to all meshes)
    MeshClutterProps clutter_props;
    bool no_shadow_cast = false;       // excluded from the lightmap bake's mesh occluders
    uint8_t brush_geo_source = 0;      // collision_mode 3 only: 0=Highest LOD, 1=Lowest LOD, 2=Collision Mesh
    std::string collision_mesh_filename; // brush_geo_source 2 only: static .v3m collided instead of the render mesh
    float draw_scale = 1.0f;           // uniform scale, sanitized by alpine_mesh_scale::sanitize
};

struct DedNote : DedObject
{
    std::vector<std::string> notes;
};

struct DedBag : DedObject
{
    // No properties available
};

struct DedCorona : DedObject
{
    uint8_t color_r = 200, color_g = 154, color_b = 228, color_a = 255;
    std::string corona_bitmap = "LightCorona04.tga";
    float cone_angle = 83.0f;        // degrees
    float intensity = 0.5f;
    float radius_distance = 0.6f;
    float radius_scale = 0.8f;
    float diminish_distance = -0.05f;
    std::string volumetric_bitmap = "LightBeam02.tga";
    float volumetric_height = 1.6f;
    float volumetric_length = 3.2f;
    bool show_in_editor = false;       // not serialized — local editor toggle
};

enum class WeatherRegionShape : int
{
    box = 0,
    sphere = 1,
};

enum class WeatherRegionType : int
{
    rain = 0,
    snow = 1,
};

struct DedWeatherRegion : DedObject
{
    WeatherRegionShape shape = WeatherRegionShape::box;
    WeatherRegionType weather_type = WeatherRegionType::rain;
    float width = 10.0f;
    float height = 10.0f;
    float depth = 10.0f;
    float radius = 5.0f;
    float density_scale = 1.0f;
    float active_distance = 0.0f;   // 0 = auto: visible distance plus the game's activity margin
    float visible_distance = 0.0f;  // 0 = auto: the weather type's own sim box half extent
    uint8_t rain_color_r = 170, rain_color_g = 190, rain_color_b = 215, rain_color_a = 110;
    float rain_fall_speed = 14.0f;
    float rain_wind_x = 1.1f;
    float rain_wind_z = 0.4f;
    float rain_streak_seconds = 0.035f;
    uint8_t snow_color_r = 235, snow_color_g = 240, snow_color_b = 255, snow_color_a = 190;
    float snow_fall_speed = 1.2f;
    float snow_sway_amplitude = 0.55f;
    float snow_sway_speed = 1.7f;
    float snow_sprite_radius = 0.035f;
    std::string snow_bitmap = "af_gbrsnowfl01.tga";
    bool always_show_range = false;
    bool initially_enabled = true;
    bool block_by_geometry = false;
    float column_width = 0.5f;
};

// Team a Vehicle Factory's spawned vehicle belongs to. Serialized as a u8, 0xFF for none.
enum class VehicleFactoryTeam : int
{
    none = -1,
    red = 0,
    blue = 1,
};

inline constexpr const char* vehicle_factory_default_class = "Jeep01";

struct DedVehicleFactory : DedObject
{
    std::string vehicle_class = vehicle_factory_default_class;
    float respawn_delay_s = 30.0f;
    VehicleFactoryTeam team = VehicleFactoryTeam::none;
    bool lock_to_team = false;
    bool active_by_default = true;
    // Turret classes only: degrees the turret may yaw either side of its spawn facing; 0 = unrestricted.
    uint8_t turret_yaw_limit_deg = 0;

    // Kept out of DedObject::vmesh so stock cleanup paths never free it; vehicle_factory.cpp owns it.
    void* preview_vmesh = nullptr;
    std::string preview_class;   // class the preview was loaded for
    bool preview_load_failed = false;
    float preview_bound_center[3] = {}; // preview mesh bounding sphere, object space
    float preview_bound_radius = 0.0f;  // 0 = no preview loaded, use the fixed fallback radius
};

struct DedProjectionCamera : DedObject
{
    // All projection settings live on the linked Display_Projection event.
};

// Navigation hint for vehicle bots. Its links to other helpers (DedObject::links, made in link mode) are the routes
// between them; the game follows each one both ways.
struct DedWaypointHelper : DedObject
{
    uint8_t helper_type = static_cast<uint8_t>(alpine_waypoint_helper::Type::ground);
    uint8_t flags = 0;
    uint8_t size_class = static_cast<uint8_t>(alpine_waypoint_helper::SizeClass::driller);
    float radius = alpine_waypoint_helper::default_radius;
};

struct DedAmbienceRegion : DedObject
{
    uint8_t shape = static_cast<uint8_t>(alpine_ambience_region::Shape::box);
    float width = alpine_ambience_region::default_size;
    float height = alpine_ambience_region::default_size;
    float depth = alpine_ambience_region::default_size;
    float radius = alpine_ambience_region::default_radius;
    std::string sound;
    float volume = alpine_ambience_region::default_volume;
    float fade_distance = alpine_ambience_region::default_fade_distance;
    float fade_time = alpine_ambience_region::default_fade_time;
    bool initially_enabled = true;
    bool always_show_range = false;
};

struct DedReflectionProbe : DedObject
{
    float width = alpine_reflection_probe::default_width;
    float height = alpine_reflection_probe::default_height;
    float depth = alpine_reflection_probe::default_depth;
    bool always_show_range = false;
};

// flags bits, shared with the game runtime's rope_flag_* constants
constexpr uint32_t ded_rope_flag_dynamic = 0x1;
constexpr uint32_t ded_rope_flag_glow = 0x2;
constexpr uint32_t ded_rope_flag_sway = 0x4;
constexpr uint32_t ded_rope_flag_zipline = rope_curve::rope_flag_zipline_bit;

// Fields the solved preview polyline depends on: pos (3), has_target, target pos (3), slack,
// segments, dangle length, target uid.
constexpr int ded_rope_preview_key_len = 11;

// Per-slot decoration extras: an instance-local transform offset plus the two optional effects.
// A plain aggregate so clone/copy/paste carry it with a single assignment.
struct DedRopeSlotFx
{
    float pos_x = 0.0f, pos_y = 0.0f, pos_z = 0.0f;
    float rot_pitch = 0.0f, rot_yaw = 0.0f, rot_roll = 0.0f;
    uint8_t flags = 0;                  // 0x1 glare, 0x2 light

    std::string glare_bitmap = "LightCorona04.tga";
    uint8_t glare_r = 255, glare_g = 255, glare_b = 255, glare_a = 255;
    float cone_angle = 90.0f;           // degrees, halved by the game at creation
    // Stock authoring factors, matching DedCorona and rope_curve.h's deco_fx defaults: negative
    // diminish distance is how stock effects.tbl spells "always visible".
    float intensity = 1.0f;
    float radius_distance = 0.6f;
    float radius_scale = 0.8f;
    float diminish_distance = -0.05f;
    std::string volumetric_bitmap;
    float volumetric_height = 0.0f;
    float volumetric_length = 0.0f;

    uint8_t light_r = 255, light_g = 255, light_b = 255;
    float light_radius = 5.0f;
    float light_intensity = 1.0f;

    bool has_glare() const { return (flags & 0x1) != 0; }
    bool has_light() const { return (flags & 0x2) != 0; }
};

struct DedRopeEmitter : DedObject
{
    int32_t target_uid = -1;           // -1 = free hanging dangle
    float dangle_length = 3.0f;        // only used when target_uid is -1
    float slack = 0.5f;
    float weight = 1.0f;
    float thickness = 0.03f;
    int32_t segments = 24;
    float uv_tiles_per_meter = 0.0f;   // 0 = stretch the texture once over the full length
    uint8_t color_r = 255, color_g = 255, color_b = 255, color_a = 255;
    std::string bitmap;
    float sway_amplitude = 0.05f;
    float sway_speed = 1.0f;
    uint32_t flags = 0;
    bool initially_on = true;

    // Decorations: up to six meshes duplicated along the rope. The name slots are kept compacted,
    // so the used ones are always deco_meshes[0..n-1] and the first empty slot ends the list.
    bool decorations_enabled = false;
    std::string deco_meshes[6];
    // Index-locked to deco_meshes: compaction moves a name and its effects together, and the wire
    // carries them as one unit.
    DedRopeSlotFx deco_fx[6];
    // 0 = fixed count, 1 = every N meters, 2 = both ends, 3 = only start, 4 = only target
    uint8_t deco_spacing_mode = 0;
    int32_t deco_count = 10;
    float deco_spacing = 1.0f;
    bool deco_random_order = false;
    uint8_t deco_orient_mode = 0;    // 0 = follow curve, 1 = upright

    // Zip line settings, only live under ded_rope_flag_zipline but kept either way
    float zip_down_speed = rope_curve::zip_default_down_speed;
    float zip_up_speed = rope_curve::zip_default_up_speed;
    uint8_t zip_direction = 0;       // rope_curve::ZipDirection

    // Viewport preview cache, never serialized: the solved polyline plus the quantized inputs it
    // was solved from, so a repaint only re-solves when something the curve depends on moved.
    std::vector<Vector3> preview_points;
    float preview_length = 0.0f;
    int32_t preview_key[ded_rope_preview_key_len] = {};
    bool preview_valid = false;
};

// Heavy per-terrain arrays. Shared copy-on-write between a terrain, the properties dialog's staging
// and clipboard copies: an edit builds a new grid and swaps the pointer, never mutating a shared one.
struct TerrainGrid
{
    uint32_t nx = 0;
    uint32_t nz = 0;
    uint32_t weight_res_mul = 1;
    std::vector<uint16_t> heights; // nx * nz
    std::vector<uint8_t> weights;  // alpine_terrain::blob_weights_bytes: two RGBA8 maps
    std::vector<uint8_t> holes;    // alpine_terrain::bitmask_bytes
    std::vector<uint8_t> diag;     // alpine_terrain::bitmask_bytes
    // alpine_terrain::overlay_map_bytes while the terrain has overlays, else empty
    std::vector<uint8_t> overlay;
    // One alpine_terrain::decoration_plane_bytes coverage plane per decoration, in list order
    std::vector<uint8_t> decoration;
};

struct DedTerrainLayer
{
    std::string texture = alpine_terrain::default_layer_texture;
    float uv_scale = alpine_terrain::default_uv_scale;
    bool triplanar = false;
};

struct DedTerrainOverlay : DedTerrainLayer
{
    bool break_tiling = true;

    DedTerrainOverlay() { texture.clear(); }
};

struct DedTerrainDecoration
{
    std::string mesh; // empty = none picked yet
    float density = alpine_terrain::default_decoration_density;
    float scale_min = alpine_terrain::default_decoration_scale;
    float scale_max = alpine_terrain::default_decoration_scale;
    float max_slope = alpine_terrain::default_decoration_slope_deg;
    float draw_distance = alpine_terrain::default_decoration_draw_distance;
    float vertical_offset = 0.0f;
    uint8_t link_layer = alpine_terrain::decoration_link_none;
    bool align_to_slope = false;
    bool random_yaw = true;
    bool casts_shadows = false;
    bool dither_fade = false;
    alpine_terrain::DecorationEdges edges = alpine_terrain::DecorationEdges::hard;

    bool operator==(const DedTerrainDecoration&) const = default;
};

// Everything a terrain carries beyond DedObject, as one copyable value.
struct DedTerrainData
{
    float cell_size = alpine_terrain::default_cell_size;
    float height_min = 0.0f;
    float height_range = alpine_terrain::default_height_range;
    uint32_t chunk_cells = alpine_terrain::default_chunk_cells;
    uint8_t lightmap_density = alpine_terrain::lightmap_density_default;
    uint8_t flags = 0; // alpine_terrain::flag_mask bits
    bool fullbright = false; // alpine_terrain::flag_fullbright
    float thickness = alpine_terrain::default_thickness;
    float skirt_depth = alpine_terrain::default_skirt_depth;
    std::string underside_texture = alpine_terrain::default_layer_texture;
    std::string crater_texture; // empty = level geomod texture
    std::vector<DedTerrainLayer> layers;
    std::vector<DedTerrainOverlay> overlays;
    std::vector<DedTerrainDecoration> decorations;
    std::shared_ptr<const TerrainGrid> grid;
    // Chunk geo mask (alpine_terrain.h) over geo_chunks_layout, the layout it was set on; read through
    // terrain_chunk_geoable, which remaps it to the current one. Empty = every chunk.
    std::vector<uint8_t> geo_chunks;
    alpine_terrain::ChunkLayout geo_chunks_layout{};
    // Written at save from the compiled rooms (terrain_build.cpp); read from the level on load.
    std::vector<alpine_terrain::ChunkMapping> build_mapping;
    // Not serialized: per chunk, the uid of the compiled room holding it in the current solid
    // (alpine_terrain::no_room_uid for a chunk with no faces), and the geometry and material
    // fingerprints (alpine_terrain.h) of the terrain it was built from.
    std::vector<int32_t> built_room_uids;
    uint64_t built_geometry_fingerprint = 0;
    uint64_t built_material_fingerprint = 0;
};

// Axis-aligned: pos is the grid origin and orient is kept at identity.
struct DedTerrain : DedObject
{
    DedTerrainData data;
    // Not serialized: a save already showed the "no compiled geometry" message box for it
    bool unbuilt_save_warned = false;
};

// orient.fvec is the direction the light travels. Fields mirror alpine_dir_light::Record.
struct DedDirectionalLight : DedObject
{
    uint8_t color_r = 255, color_g = 255, color_b = 255;
    float intensity = alpine_dir_light::default_intensity;
    bool initially_on = true;
    alpine_dir_light::Shape shape = alpine_dir_light::Shape::none;
    float extent_x = alpine_dir_light::default_extent; // box width, sphere/cylinder radius
    float extent_y = alpine_dir_light::default_extent; // box height, cylinder length
    float extent_z = alpine_dir_light::default_extent; // box depth
    float box_yaw = 0.0f;                              // degrees about world Y, box only
    float feather = 0.0f;
    float spread = 0.0f;                               // degrees, baked penumbra
    bool cast_baked_shadows = true;
    bool liquid_occludes = true;
    bool sky_passes = true;
    bool outside_casts = true;
    bool affects_meshes = true;
    alpine_dir_light::MeshMode mesh_mode = alpine_dir_light::MeshMode::lightmap_scaled;
    bool always_show_range = false;
};

// The level sun's viewport handle: pos and orient are derived from the level properties every frame.
struct DedSunArrow : DedObject
{
};

struct DedBoltEmitter : DedObject
{
    char pad_94[0x98 - 0x94];
    int target_uid;                    // 0x98 — -1 when unset
    char pad_9C[0xC4 - 0x9C];
    VString bitmap;                    // 0xC4 — bolt texture filename
    char pad_CC[0xD4 - 0xCC];

    // Copies every field, the bolt's own uid and its target included, into the runtime bolt the
    // viewport draws (+0x94), which looks both endpoints up by those uids every frame.
    // The properties dialog runs this on close; a field changed anywhere else must run it too.
    void sync_preview()
    {
        AddrCaller{0x0044D0D0}.this_call(this);
    }
};
static_assert(sizeof(DedBoltEmitter) == 0xD4, "DedBoltEmitter size mismatch");


struct CDialog_mbrs
{
    char padding[0x4C]; // placeholder
    CWnd* m_pParentWnd; // owner PreModal disables, read at 0x0052F3C2
    HWND m_hWndTop;     // the window PostModal re-enables, written through at 0x0052F3CC
    char padding2[0x4];
};

struct CDialog
{
    void* _vft;
    CDialog_mbrs _d;

    // Disables the owner and registers the modal state, returning the window to parent the dialog
    // to. Both halves are the whole of what CColorDialog::DoModal does around ChooseColorA.
    HWND PreModal()
    {
        return AddrCaller{0x0052F3A9}.this_call<HWND>(this);
    }

    void PostModal()
    {
        AddrCaller{0x0052F3E3}.this_call(this);
    }
};
static_assert(sizeof(CDialog) == 0x5C, "CDialog size mismatch!");
static_assert(offsetof(CDialog, _d.m_pParentWnd) == 0x50, "m_pParentWnd offset mismatch!");
static_assert(offsetof(CDialog, _d.m_hWndTop) == 0x54, "m_hWndTop offset mismatch!");

struct CColorDialog : CDialog
{
    CHOOSECOLORA m_cc;
};
static_assert(offsetof(CColorDialog, m_cc) == 0x5C, "CColorDialog m_cc offset mismatch!");

// MFC's CCmdUI, which CN_UPDATE_COMMAND_UI passes as pExtra: Enable(BOOL) and SetCheck(int) are its first virtuals
struct CCmdUI
{
    void enable(BOOL on)
    {
        AddrCaller{(*reinterpret_cast<uintptr_t**>(this))[0]}.this_call(this, on);
    }

    void set_check(int check)
    {
        AddrCaller{(*reinterpret_cast<uintptr_t**>(this))[1]}.this_call(this, check);
    }
};

// RED's float spinner: a runtime child dialog (id 0) holding edit 1234 and up-down 1228. It parses the edit's text
// into `value` only on EN_KILLFOCUS (0x0044B060, message map 0x005569A8), clearing `valid` when it does not parse.
struct DedFloatSpinner
{
    CWnd wnd;           // CDialog base (template 209, ctor 0x0044AD00)
    char _pad_3C[0xAC - 0x3C];
    CWnd edit;          // +0xAC
    bool modified;      // +0xE8
    bool valid;         // +0xE9 (FUN_0044AE00)
    char _pad_EA[2];
    float min_value;    // +0xEC
    float max_value;    // +0xF0
    float step;         // +0xF4
    int decimals;       // +0xF8
    void (*on_change)(); // +0xFC
    char _pad_100[0x110 - 0x100];
    float value;        // +0x110

    // FUN_0044b180: clamps v to the range, stores it and shows it in the edit when there is one
    void set(float v)
    {
        AddrCaller{0x0044B180}.this_call(this, v);
    }

    // RED has no enable routine for it; disabling the children too makes it look disabled
    void enable(bool on)
    {
        HWND hwnd = wnd._d.m_hWnd;
        EnableWindow(hwnd, on);
        for (HWND child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            EnableWindow(child, on);
        }
    }
};
static_assert(offsetof(DedFloatSpinner, edit) == 0xAC);
static_assert(offsetof(DedFloatSpinner, valid) == 0xE9);
static_assert(offsetof(DedFloatSpinner, min_value) == 0xEC);
static_assert(offsetof(DedFloatSpinner, max_value) == 0xF0);
static_assert(offsetof(DedFloatSpinner, on_change) == 0xFC);
static_assert(offsetof(DedFloatSpinner, value) == 0x110);

// The int counterpart of DedFloatSpinner (constructor 0x0044BB30).
struct DedIntSpinner
{
    char _pad_00[0xEC];
    int min_value; // +0xEC
    int max_value; // +0xF0
    char _pad_F4[0x108 - 0xF4];
    int value;     // +0x108

    // FUN_0044bf40: clamps v to the range, stores it and shows it in the edit when there is one
    void set(int v)
    {
        AddrCaller{0x0044BF40}.this_call(this, v);
    }
};
static_assert(sizeof(DedIntSpinner) == 0x10C);
static_assert(offsetof(DedIntSpinner, min_value) == 0xEC);
static_assert(offsetof(DedIntSpinner, max_value) == 0xF0);
static_assert(offsetof(DedIntSpinner, value) == 0x108);

// Level Properties (FUN_00402300 runs it modally; OnInitDialog 0x00467540 builds the fog spinners)
struct CLevelDialog : CDialog
{
    char _pad_5C[0x264 - 0x5C];
    DedFloatSpinner* fog_near_spinner; // +0x264
    DedFloatSpinner* fog_far_spinner;  // +0x268
};
static_assert(offsetof(CLevelDialog, fog_near_spinner) == 0x264);
static_assert(offsetof(CLevelDialog, fog_far_spinner) == 0x268);

// Light Properties (ctor FUN_004684e0, template 152; OnInitDialog 0x00468C30)
struct CLightDialog : CDialog
{
    char _pad_5C[0x390 - 0x5C];
    int initial_state;                          // +0x390, combo 1082's selection (0x00469440)
    char _pad_394[0x3B8 - 0x394];
    DedFloatSpinner* on_intensity_spinner;      // +0x3B8
    DedFloatSpinner* on_time_spinner;           // +0x3BC
    DedFloatSpinner* on_time_variance_spinner;  // +0x3C0
    DedFloatSpinner* off_intensity_spinner;     // +0x3C4
    DedFloatSpinner* off_time_spinner;          // +0x3C8
    DedFloatSpinner* off_time_variance_spinner; // +0x3CC

    CWnd* get_dlg_item(int id)
    {
        return AddrCaller{0x00532FEC}.this_call<CWnd*>(this, id);
    }

    // FUN_00483ba0 on CWnd::GetDlgItem(id): destroys that placeholder and creates spinner in its place, after
    // insert_after in the tab order; returns spinner
    void* replace_placeholder(int id, DedFloatSpinner* spinner, void* insert_after)
    {
        return AddrCaller{0x00483BA0}.c_call<void*>(this, get_dlg_item(id), spinner, insert_after);
    }
};
static_assert(offsetof(CLightDialog, initial_state) == 0x390);
static_assert(offsetof(CLightDialog, on_intensity_spinner) == 0x3B8);
static_assert(offsetof(CLightDialog, on_time_spinner) == 0x3BC);
static_assert(offsetof(CLightDialog, off_time_variance_spinner) == 0x3CC);

// Entity Properties (0x00403510 runs it modally; OnInitDialog 0x0045D870 looks up the class)
struct CEntityDialog : CDialog
{
    char _pad_5C[0xB9C - 0x5C];
    CString class_name; // +0xB9C
};
static_assert(offsetof(CEntityDialog, class_name) == 0xB9C);

// Clutter Properties (0x00405D50 runs it modally; OnInitDialog 0x004582F0 looks up the class)
struct CClutterDialog : CDialog
{
    char _pad_5C[0x110 - 0x5C];
    CString class_name; // +0x110
    char _pad_114[0x130 - 0x114];
    bool same_class;    // +0x130 set when every selected clutter has class_name
};
static_assert(offsetof(CClutterDialog, class_name) == 0x110);
static_assert(offsetof(CClutterDialog, same_class) == 0x130);

struct CEdit : CWnd
{
    // placeholder
};
static_assert(sizeof(CEdit) == 0x3C, "CEdit size mismatch!");

struct CStatic : CWnd
{
    // placeholder
};
static_assert(sizeof(CStatic) == 0x3C, "CStatic size mismatch!");

struct CButton : CWnd
{
    // placeholder
};
static_assert(sizeof(CButton) == 0x3C, "CButton size mismatch!");

// can probably (hopefully) be deleted now, waiting to confirm
struct CEventDialog : CDialog
{
    // Base class fields
    CEdit field_5C;
    CString field_98;
    CString field_9C; // Script name field
    CStatic field_A0;
    CWnd field_DC;
    CString field_118; // Delay field
    CStatic field_11C;
    CComboBox field_158;
    CString field_194; // Class name field
    CButton field_198;
    CStatic field_1D4;
    CComboBox field_210;
    CString field_24C;
    CEdit field_250;
    CStatic field_28C;
    CString field_2C8;
    CEdit field_2CC;
    CStatic field_308;
    CString field_344;
    int field_348;
    CStatic field_34C;
    CWnd field_388;
    CString field_3C4;
    CStatic field_3C8;
    CWnd field_404;
    CString field_440;
    CStatic field_444;
    CEdit field_480;
    CString field_4BC;
    CStatic field_4C0;
    CWnd field_4FC;
    CString field_538;
    CStatic field_53C;
    CWnd field_578;
    CString field_5B4;
    CStatic field_5B8;
    CEdit field_5F4;
    CString field_630;
    int field_634;
    CStatic field_638;
    CComboBox field_674;
    CString field_6B0;
    CButton field_6B4;
    int field_6F0;
    int field_6F4;
    CStatic field_6F8;
    CEdit field_734;
    CString field_770;
    CStatic field_774;
    CEdit field_7B0;
    CString field_7EC;
    int field_7F0;
    CStatic field_7F4;
    CEdit field_830;
    CString field_86C;
    int field_870;
    CStatic field_874;
    CEdit field_8B0;
    CString field_8EC;
    CStatic field_8F0;
    CComboBox field_92C;
    int field_968;
    CStatic field_96C;
    CEdit field_9A8;
    CString field_9E4;
    CStatic field_9E8;
    CEdit field_A24;
    CEdit field_A60;
    int field_A9C;
    CStatic field_AA0;
    CEdit field_ADC;
    CString field_B18;
    CStatic field_B1C;
    CComboBox field_B58;
    int field_B94;
    CStatic field_B98;
    CWnd field_BD4;
    CString field_C10;
    CStatic field_C14;
    CWnd field_C50;
    CString field_C8C;
    CStatic field_C90;
    CComboBox field_CCC;
    CString field_D08;
    CStatic field_D0C;
    CWnd field_D48;
    CString field_D84;
    CStatic field_D88;
    CEdit field_DC4;
    CString field_E00;
    int field_E04;
    CStatic field_E08;
    CEdit field_E44;
    CString field_E80;
    CStatic field_E84;
    CEdit field_EC0;
    CString field_EFC; // template 222 as str1
    int field_F00;     // template 222 as bool1
    CStatic field_F04;
    CComboBox field_F40;
    CString field_F7C;
    CStatic field_F80;
    CComboBox field_FBC;
    CString field_FF8;
    CStatic field_FFC;
    CWnd field_1038;
    CString field_1074;
    int field_1078;
    CStatic field_107C;
    CEdit field_10B8;
    CString field_10F4;
    CStatic field_10F8;
    CComboBox field_1134;
    CString field_1170;
    int field_1174;
    int field_1178;
    CStatic field_117C;
    CComboBox field_11B8;
    int field_11F4;
    CStatic field_11F8;
    CComboBox field_1234;
    int field_1270;
    CStatic field_1274;
    CComboBox field_12B0;
    int field_12EC;
    CStatic field_12F0;
    CComboBox field_132C;
    int field_1368;
    CStatic field_136C;
    CComboBox field_13A8;
    int field_13E4;
    CStatic field_13E8;
    CEdit field_1424;
    CString field_1460;
    CStatic field_1464;
    CEdit field_14A0;
    int field_14DC;
    int field_14E0;
    int field_14E4;
    int field_14E8;
    int field_14EC;
    int field_14F0;
    int field_14F4; // used as bool1 in template 291
    CStatic field_14F8[2];
    CEdit field_1570[2];
    CString field_15E8[2];
    CStatic field_15F0[2];
    CEdit field_1668[2];
    CString field_16E0[2];
    CStatic field_16E8;
    char field_1724[3264]; // Large array field, treat as a CString starting at specified offset
    CString field_23E4;
    char field_23E8;
    char field_23E9;
    char padding1[2];
    int field_23EC; // stores template id
    int field_23F0;
    int field_23F4;
    int field_23F8;
};
static_assert(sizeof(CEventDialog) == 0x23FC, "CEventDialog size mismatch!");
static_assert(offsetof(CEventDialog, field_5C) == 0x5C, "field_5C offset mismatch!");
static_assert(offsetof(CEventDialog, field_98) == 0x98, "field_98 offset mismatch!");
static_assert(offsetof(CEventDialog, field_1724) == 0x1724, "field_1724 offset mismatch!");

struct CCmdTarget_mbrs
{
    char padding[0x18];
};
static_assert(sizeof(CCmdTarget_mbrs) == 0x18);

struct CDocument_mbrs : CCmdTarget_mbrs
{
    CString m_strTitle;
    CString m_strPathName;
    void* m_pDocTemplate;
    char m_viewList[0x1C]; // CPtrList
    BOOL m_bModified;
    BOOL m_bAutoDelete;
    BOOL m_bEmbedded;
};
static_assert(sizeof(CDocument_mbrs) == 0x4C);

struct CDocument
{
    void* _vft;
    CDocument_mbrs _d;

    CString GetPathName()
    {
        return AddrCaller{0x0044A520}.this_call<CString>(this);
    }
};
static_assert(sizeof(CDocument) == 0x50);

struct CDedDoc : CDocument
{
    char LoadSaveLevel(const char* path, int is_load, int is_autosave)
    {
        return AddrCaller{0x0041CCE0}.this_call<char>(this, path, is_load, is_autosave);
    }
};
static_assert(sizeof(CDedDoc) == sizeof(CDocument));

struct VFile
{
    int DirId;
    char bExists;
    char szFilename[259];
    void* pPackfileEntry;
    int bCdFile;
    int open_file_index;

    void rw_matrix(Matrix3* mat, int ver, Matrix3* deflt)
    {
        AddrCaller{0x004D1820}.this_call(this, mat, ver, deflt);
    }

    int get_version()
    {
        return AddrCaller{0x004CF680}.this_call<int>(this);
    }
};
static_assert(sizeof(VFile) == 0x114);

bool get_is_saving_af_version();

static auto& editor_file_default_matrix = *reinterpret_cast<Matrix3*>(0x01642060);

struct CFrameWnd : CWnd
{
    char padding_frame[0xC];
    // m_hAccelTable: LoadAccelTable (0x005400AC) stores it, GetDefaultAccelerator (0x005400D2) reads it
    HACCEL accel_table; // +0x48
    char padding_frame_tail[0x70];
};
static_assert(offsetof(CFrameWnd, accel_table) == 0x48);
static_assert(sizeof(CFrameWnd) == 0xBC);

// The Camera speed list in the top bar (IDD_MAIN_FRAME_TOP_BAR)
constexpr int editor_camera_speed_combo = 1044;
// The top bar's Mode list, whose items are the edit modes' names
constexpr int editor_mode_combo = 1047;
// The top bar's Grid list, and its hidden unit label
constexpr int editor_grid_size_combo = 1042;
constexpr int editor_grid_unit_label = 1380;

struct CMainFrame : CFrameWnd
{
    void* views[4];
    void* unk_view;
    CDedDoc* doc;
    VString field_D4;
    char dialog_bar[0x88]; // CDialogBar
    char status_bar[0x7C]; // CStatusBar
    char splitter[0x26C]; // CDedSplitterWnd
    float grid_size_available_values[12];
    float rotate_by_available_vals[8];
    int texture_grid_size_available_values[8];
    int grid_size_index;
    int rotate_by_index;
    int texture_grid_size_index;
    float camera_speed_allowed_values[6];
    int camera_speed_index;
    // Steps down by 0.2 per press of its key, back to 1 past 0; the grid is not drawn below 0.2
    float grid_brightness;
    COLORREF custom_colors[16];
    int favorite_textures[8];
    bool play_no_tnl;
    char padding_tail[3];
    struct PreferencesDialog* preferences_dlg;

    void MaximizeActiveViewport()
    {
        AddrCaller{0x004476E0}.this_call(this);
    }

    void RestoreAllViewports()
    {
        AddrCaller{0x00447670}.this_call(this);
    }

    void OnCalculateLighting()
    {
        AddrCaller{0x00449680}.this_call(this);
    }

    // The top bar Camera speed (m/s) at camera_speed_index
    float camera_speed()
    {
        return AddrCaller{0x00448A10}.this_call<float>(this);
    }

    // The Camera speed list's CBN_SELCHANGE: reads its selection into camera_speed_index and gives the four views
    // that speed
    void on_camera_speed_changed()
    {
        AddrCaller{0x00449790}.this_call(this);
    }

    // The top bar (IDD_MAIN_FRAME_TOP_BAR), created by CMainFrame::OnCreate at 0x00447197
    HWND top_bar_hwnd()
    {
        return WndToHandle(reinterpret_cast<CWnd*>(dialog_bar));
    }

    // AFX_IDW_STATUS_BAR (0x00447277); WM_SETTEXT / WM_GETTEXT address its message pane
    HWND status_bar_hwnd()
    {
        return WndToHandle(reinterpret_cast<CWnd*>(status_bar));
    }
};
static_assert(sizeof(CMainFrame) == 0x550);
static_assert(offsetof(CMainFrame, doc) == 0xD0);
static_assert(offsetof(CMainFrame, dialog_bar) == 0xDC);
static_assert(offsetof(CMainFrame, status_bar) == 0x164);
static_assert(offsetof(CMainFrame, custom_colors) == 0x4E8, "custom_colors offset mismatch!");
static_assert(offsetof(CMainFrame, texture_grid_size_available_values) == 0x49C);
static_assert(offsetof(CMainFrame, grid_size_index) == 0x4BC);
static_assert(offsetof(CMainFrame, texture_grid_size_index) == 0x4C4);
static_assert(offsetof(CMainFrame, grid_brightness) == 0x4E4);

static auto& g_main_frame = addr_as_ref<CMainFrame*>(0x006F9E68);
static auto& g_app_main_wnd = addr_as_ref<CWnd*>(0x006F9DBC); // the app's m_pMainWnd

// CDocument::OnCloseDocument destroys the main frame before deleting the document, and RED never clears
// g_main_frame; CWnd::OnNcDestroy (0x00530BA4) clears m_pMainWnd first
inline bool editor_main_frame_alive()
{
    return g_app_main_wnd != nullptr;
}

// The status bar is ANSI: the code page's multiplication sign
constexpr char status_times_sign = '\xD7';

// Its pane 0 takes SetWindowText
inline HWND editor_status_bar()
{
    const HWND bar = g_main_frame ? g_main_frame->status_bar_hwnd() : nullptr;
    return bar && IsWindow(bar) ? bar : nullptr;
}

static auto& g_maximized_viewport = addr_as_ref<int>(0x0057B9C0);
