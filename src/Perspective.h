#pragma once
#include <cmath>

namespace miau {
struct Vec3 { float x, y, z; };
struct Projected { float x, y, depth; };

// Camera sits on +Z and looks towards the origin. Positive Z is nearer.
struct Perspective {
    float cosine, sine, centerX, centerY, scale;
    float pitch=0,roll=0;
    static constexpr float distance = 520.0f;
    Vec3 Rotate(Vec3 p) const {
        const Vec3 yaw{p.x*cosine+p.z*sine,p.y,-p.x*sine+p.z*cosine};
        const Vec3 tilt{yaw.x,yaw.y*std::cos(pitch)-yaw.z*std::sin(pitch),
                       yaw.y*std::sin(pitch)+yaw.z*std::cos(pitch)};
        return {tilt.x*std::cos(roll)-tilt.y*std::sin(roll),
                tilt.x*std::sin(roll)+tilt.y*std::cos(roll),tilt.z};
    }
    Projected Project(Vec3 p) const {
        p = Rotate(p);
        const float depth = distance - p.z;
        const float factor = scale * distance / depth;
        return {centerX + p.x * factor, centerY + p.y * factor, depth};
    }
    bool Visible(Vec3 normal, float plane) const {
        return Rotate(normal).z * distance > plane;
    }
};
} // namespace miau
