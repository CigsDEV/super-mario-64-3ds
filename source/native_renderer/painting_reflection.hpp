#pragma once
#include "game_model_pose.hpp"
#include <array>

namespace sm64ds::render::game {
// A retail ripple is a column of interleaved left/right vertices per strip.
// PICA draws each quad as (0,1,2), (0,2,3). Rotate the first DS triangle
// cyclically so both triangles use the same diagonal and preserve winding.
inline constexpr unsigned max_painting_rows = 30;
template<class Point>
void painting_strip_quads(unsigned side, Point point, Vertex* out) {
    std::array<Vertex, max_painting_rows> left;
    for (unsigned y=0; y<side; ++y) left[y] = point(0, y);
    for (unsigned x=1; x<side; ++x) {
        auto a = left[0];
        left[0] = point(x, 0);
        for (unsigned y=1; y<side; ++y) {
            const auto c = left[y];
            left[y] = point(x, y);
            *out++ = c;
            *out++ = a;
            *out++ = left[y-1];
            *out++ = left[y];
            a = c;
        }
    }
}

// Overlay 80's reflective gates load diag(64,-64,1), multiply by the
// object-to-view matrix, and latch (64,64) texels before each normal stream.
struct PaintingReflection {
    std::int32_t coefficient[2][3]{};
    float normalize[2]{};

    void prepare(const Affine& pose, std::uint32_t texture) noexcept {
        for (unsigned axis = 0; axis < 3; ++axis) {
            const auto x = std::uint32_t(pose.value[axis * 3]);
            const auto y = std::uint32_t(pose.value[axis * 3 + 1]);
            coefficient[0][axis] = std::int32_t(x << 10);
            coefficient[1][axis] = std::int32_t(0u - (y << 10));
        }
        for (unsigned i = 0; i < 2; ++i) {
            const unsigned dimension = 8u << ((texture >> (20 + 3 * i)) & 7u);
            normalize[i] = 1.f / (16 * dimension);
        }
    }

    void coordinates(std::uint32_t packed, float& u, float& v) const noexcept {
        std::int32_t normal[3];
        for (unsigned i = 0; i < 3; ++i) {
            const int raw = int((packed >> (10 * i)) & 1023u);
            normal[i] = (raw ^ 512) - 512;
        }
        const auto coordinate = [&](unsigned i) {
            std::int64_t dot = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
                dot += std::int64_t(normal[axis]) * coefficient[i][axis];
            const auto texel = std::int16_t((dot >> 21) + 0x400);
            return texel * normalize[i];
        };
        u = coordinate(0);
        v = coordinate(1);
    }
};
}
