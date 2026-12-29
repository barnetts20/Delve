#pragma once

#include <cmath>

namespace delve
{
// Rules space: meters, X forward, Y right, Z up.
// Same axes as Unreal, which only differs by using centimeters.
struct Vec3
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }

inline double Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double Length(const Vec3& v) { return std::sqrt(Dot(v, v)); }

// Returns the fallback when the vector is too short to have a direction.
inline Vec3 NormalizeOr(const Vec3& v, const Vec3& fallback)
{
    const double length = Length(v);
    return length > 1e-9 ? v * (1.0 / length) : fallback;
}

inline constexpr double kPi = 3.14159265358979323846;
inline double DegreesToRadians(double degrees) { return degrees * (kPi / 180.0); }
}
