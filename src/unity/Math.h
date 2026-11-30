// Unity value types used by the struct-returning / struct-taking APIs.
//
// Layouts are pinned with static_asserts; they are plain blittable math types
// and have not changed across Unity versions in meaningful ways.
#pragma once

#include <cmath>
#include <cstdint>

namespace pha::unity {

struct Vector2 {
    float x = 0.0f;
    float y = 0.0f;

    Vector2() = default;
    Vector2(float x, float y) : x(x), y(y) {}

    float Length() const { return std::sqrt(x * x + y * y); }
    float SqLength() const { return x * x + y * y; }
};

struct Vector3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vector3() = default;
    Vector3(float x, float y, float z) : x(x), y(y), z(z) {}

    float Length() const { return std::sqrt(x * x + y * y + z * z); }
    float SqLength() const { return x * x + y * y + z * z; }

    Vector3 operator+(const Vector3& other) const { return {x + other.x, y + other.y, z + other.z}; }
    Vector3 operator-(const Vector3& other) const { return {x - other.x, y - other.y, z - other.z}; }
    Vector3 operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
    Vector3 operator/(float scale) const { return {x / scale, y / scale, z / scale}; }
    Vector3& operator+=(const Vector3& other) {
        x += other.x;
        y += other.y;
        z += other.z;
        return *this;
    }
    Vector3& operator-=(const Vector3& other) {
        x -= other.x;
        y -= other.y;
        z -= other.z;
        return *this;
    }
    Vector3 operator-() const { return {-x, -y, -z}; }

    static float Dot(const Vector3& a, const Vector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Vector3 Cross(const Vector3& a, const Vector3& b) {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    static float Distance(const Vector3& a, const Vector3& b) { return (a - b).Length(); }
};

struct Vector4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct Quaternion {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    Quaternion() = default;
    Quaternion(float x, float y, float z, float w) : x(x), y(y), z(z), w(w) {}
};

struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

// Unity stores Color32 as four bytes behind an explicit-layout union
// (int rgba / byte r,g,b,a). The IDA database flattened that union into eight
// sequential bytes, which shifted every layout containing a Color32; the
// SharpDump metadata offsets prove it is four bytes.
struct Color32 {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 0;

    int32_t rgba() const {
        return static_cast<int32_t>(r) | (static_cast<int32_t>(g) << 8) |
               (static_cast<int32_t>(b) << 16) | (static_cast<int32_t>(a) << 24);
    }
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

struct Matrix4x4 {
    // Unity stores matrix elements in column-major order (m00..m33).
    float m[16] = {};

    static Matrix4x4 Identity() {
        Matrix4x4 result;
        result.m[0] = result.m[5] = result.m[10] = result.m[15] = 1.0f;
        return result;
    }
};

struct Vector2Int {
    int32_t x = 0;
    int32_t y = 0;

    Vector2Int() = default;
    Vector2Int(int32_t x, int32_t y) : x(x), y(y) {}
};

struct Vector3Int {
    int32_t x = 0;
    int32_t y = 0;
    int32_t z = 0;

    Vector3Int() = default;
    Vector3Int(int32_t x, int32_t y, int32_t z) : x(x), y(y), z(z) {}
};

struct Ray {
    Vector3 origin;
    Vector3 direction;
};

struct RaycastHit {
    Vector3 point;
    Vector3 normal;
    unsigned int faceID = 0;
    float distance = 0.0f;
    Vector2 uv;
    int collider = 0;
};

struct Bounds {
    Vector3 center;
    Vector3 extents;
};

struct BoundsInt {
    Vector3Int position;
    Vector3Int size;
};

struct Plane {
    Vector3 normal;
    float distance = 0.0f;
};

struct LayerMask {
    int32_t m_Mask = 0;
};

static_assert(sizeof(Vector2) == 0x08, "Vector2 layout");
static_assert(sizeof(Vector3) == 0x0C, "Vector3 layout");
static_assert(sizeof(Vector4) == 0x10, "Vector4 layout");
static_assert(sizeof(Quaternion) == 0x10, "Quaternion layout");
static_assert(sizeof(Color) == 0x10, "Color layout");
static_assert(sizeof(Color32) == 0x04, "Color32 layout");
static_assert(sizeof(Rect) == 0x10, "Rect layout");
static_assert(sizeof(Matrix4x4) == 0x40, "Matrix4x4 layout");
static_assert(sizeof(Ray) == 0x18, "Ray layout");
static_assert(sizeof(RaycastHit) == 0x2C, "RaycastHit layout");
static_assert(sizeof(Bounds) == 0x18, "Bounds layout");
static_assert(sizeof(BoundsInt) == 0x18, "BoundsInt layout");
static_assert(sizeof(Plane) == 0x10, "Plane layout");
static_assert(sizeof(LayerMask) == 0x04, "LayerMask layout");
static_assert(sizeof(Vector2Int) == 0x08, "Vector2Int layout");
static_assert(sizeof(Vector3Int) == 0x0C, "Vector3Int layout");

}  // namespace pha::unity
