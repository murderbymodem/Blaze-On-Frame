// Where the pilot's head is, from the headset or from the environment for tests.
//
// A pose is a matrix that turns the game's camera space (X right, Y up, Z
// forward, row vectors) into the space of the turned and moved head:
//     point_seen_by_the_head = point_seen_by_the_camera * pose
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ggb {

inline constexpr float kUnitsPerMetre = 10.0f;  // the range readout and object positions agree on this

struct Matrix {
    float m[16];
};

inline constexpr Matrix kIdentity{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};

inline Matrix operator*(const Matrix &a, const Matrix &b) {
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            r.m[i * 4 + j] = 0.0f;
            for (int k = 0; k < 4; ++k) r.m[i * 4 + j] += a.m[i * 4 + k] * b.m[k * 4 + j];
        }
    return r;
}

// The inverse of a rotation and translation.
inline Matrix inverse(const Matrix &a) {
    Matrix r = kIdentity;
    const auto minor = [&](int i, int j) {  // of the 3 x 3 part, with its sign
        const int i1 = (i + 1) % 3, i2 = (i + 2) % 3, j1 = (j + 1) % 3, j2 = (j + 2) % 3;
        return a.m[i1 * 4 + j1] * a.m[i2 * 4 + j2] - a.m[i1 * 4 + j2] * a.m[i2 * 4 + j1];
    };
    const float size = a.m[0] * minor(0, 0) + a.m[1] * minor(0, 1) + a.m[2] * minor(0, 2);
    const bool turned = std::fabs(size - 1.0f) < 1e-3f;  // and nothing else: then this is exact
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i * 4 + j] = turned ? a.m[j * 4 + i] : minor(j, i) / size;
    for (int j = 0; j < 3; ++j) r.m[12 + j] = -(a.m[12] * r.m[j] + a.m[13] * r.m[4 + j] + a.m[14] * r.m[8 + j]);
    return r;
}

struct HeadPose {
    Matrix matrix = kIdentity;
    bool active = false;
};

// From an orientation (quaternion) and a position in metres as OpenXR gives
// them: X right, Y up, Z backward.
inline HeadPose pose_from_headset(const float q[4], const float p[3]) {
    const float x = q[0], y = q[1], z = -q[2], w = -q[3];  // the same turn, seen with Z forward
    const float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                           {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                           {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    const float at[3] = {p[0] * kUnitsPerMetre, p[1] * kUnitsPerMetre, -p[2] * kUnitsPerMetre};
    HeadPose pose;
    pose.active = true;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) pose.matrix.m[i * 4 + j] = r[i][j];  // column j is the head's axis j
        pose.matrix.m[12 + j] = -(at[0] * r[0][j] + at[1] * r[1][j] + at[2] * r[2][j]);
    }
    return pose;
}

// GGB_LOOK="yaw,pitch[,roll[,right,up,forward]]": degrees (right, up and
// clockwise are positive) and centimetres.
inline HeadPose test_pose() {
    static const HeadPose pose = [] {
        HeadPose p;
        const char *spec = std::getenv("GGB_LOOK");
        float yaw = 0, pitch = 0, roll = 0, x = 0, y = 0, z = 0;
        if (!spec || std::sscanf(spec, "%f,%f,%f,%f,%f,%f", &yaw, &pitch, &roll, &x, &y, &z) < 2) return p;
        constexpr float kRadians = 3.14159265f / 180.0f;
        const float cy = std::cos(yaw * kRadians), sy = std::sin(yaw * kRadians);
        const float cp = std::cos(pitch * kRadians), sp = std::sin(pitch * kRadians);
        const float cr = std::cos(roll * kRadians), sr = std::sin(roll * kRadians);
        Matrix at = kIdentity;
        at.m[12] = -x * kUnitsPerMetre / 100, at.m[13] = -y * kUnitsPerMetre / 100, at.m[14] = -z * kUnitsPerMetre / 100;
        p.matrix = at * Matrix{{cy, 0, sy, 0, 0, 1, 0, 0, -sy, 0, cy, 0, 0, 0, 0, 1}} *
                   Matrix{{1, 0, 0, 0, 0, cp, sp, 0, 0, -sp, cp, 0, 0, 0, 0, 1}} *
                   Matrix{{cr, sr, 0, 0, -sr, cr, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        p.active = true;
        return p;
    }();
    return pose;
}

// The newest pose; the headset's loop writes it before each picture pair.
inline HeadPose g_head = test_pose();
// The pose the game's own view matrix has in it, since its last step.
inline Matrix g_view_pose = kIdentity;

}  // namespace ggb
