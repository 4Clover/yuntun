#pragma once
#include "CardFlip.h"

struct CardVector {
    float x, y, z;
    CardVector operator+(CardVector v) const { return {x + v.x, y + v.y, z + v.z}; }
    CardVector operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
    float Dot(CardVector v) const { return x * v.x + y * v.y + z * v.z; }
};

struct CardBasis {
    CardVector right, down, normal;

    CardVector Transform(CardVector p) const {
        return right * p.x + down * p.y + normal * p.z;
    }

    CardVector Inverse(CardVector p) const {
        return {right.Dot(p), down.Dot(p), normal.Dot(p)};
    }

    CardBasis Apply(CardBasis local) const {
        return {Transform(local.right), Transform(local.down), Transform(local.normal)};
    }

    static CardBasis Hover(float x, float y, float degrees) {
        constexpr float radians = CardFlip::pi / 180.f;
        const float limit = std::clamp(degrees, 0.f, 45.f) * radians;
        const float yaw = std::clamp(x, -1.f, 1.f) * limit;
        const float pitch = -std::clamp(y, -1.f, 1.f) * limit;
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        return {{cy, 0, -sy}, {sy * sp, cp, cy * sp}, {sy * cp, -sp, cy * cp}};
    }

    static CardBasis Turn(float direction, float cosine, float sine) {
        const float x = -std::sin(direction), y = std::cos(direction);
        const float turn = 1.f - cosine;
        const float pair = x * y * turn;
        return {{cosine + x * x * turn, pair, -y * sine},
            {pair, cosine + y * y * turn, x * sine},
            {y * sine, -x * sine, cosine}};
    }
};

struct CardProjection {
    static constexpr float depth = 3.3f;
    static constexpr float thickness = .0216f;
    static constexpr float recordHeight = .010f;
    static constexpr float recordRadius = .835f;

    float fit = 1.f, half, center;
    static constexpr float faceHeight = .5f * thickness;
    float rimMix = 0.f, peerA = 1.f, peerB = 0.f;
    bool back = false;
    CardBasis view{};
    CardVector eye{};
    CardVector rayRight{}, rayDown{};
    struct Point { float x, y; };

    CardProjection(int size, float mouseX, float mouseY, float degrees = 4.5f,
        const CardFlip* flip = nullptr) : half(size * .5f), center((size - 1) * .5f) {
        back = flip && flip->Back();
        const CardBasis hover = CardBasis::Hover(mouseX, mouseY, degrees);
        CardBasis turn{{1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}};
        constexpr float minDepth = .035f;
        float depthWeight = 1.f;
        fit = RestFit(hover);
        if (flip && flip->active) {
            const auto movement = flip->Pose();
            const float cosine = std::cos(movement.angle);
            const float sine = std::sin(movement.angle);
            turn = CardBasis::Turn(movement.axis, cosine, sine);
            // Reduce perspective along the hover plane's normal during the
            // turn. The pivot and the scale at the pivot stay fixed.
            const float side = cosine * cosine;
            const float desiredDepth = minDepth + (1.f - minDepth) * side * side;
            depthWeight = std::max(minDepth, DepthLimit(hover, turn, desiredDepth));
            auto camera = hover.Inverse({0.f, 0.f, depth});
            camera.z /= depthWeight;
            const bool reverse = camera.Dot(turn.normal) < 0.f;
            const CardBasis mount = CardBasis::Turn(movement.restAxis, -1.f, 0.f);
            if (reverse) turn = turn.Apply(mount);
            back = back != reverse;
            rimMix = reverse ? 1.f - movement.rimMix : movement.rimMix;
            peerA = mount.right.x;
            peerB = mount.right.y;
        }
        const CardBasis lens{hover.right, hover.down, hover.normal * depthWeight};
        view = lens.Apply(turn);
        auto toCard = [&](CardVector world) {
            auto local = hover.Inverse(world);
            local.z /= depthWeight;
            return turn.Inverse(local);
        };
        rayRight = toCard({1.f, 0.f, 0.f});
        rayDown = toCard({0.f, 1.f, 0.f});
        eye = toCard({0.f, 0.f, depth});
    }

    Point Project(float x, float y, float z = 0.f) const {
        const auto point = view.Transform({x, y, z + faceHeight});
        const float scale = half * fit / (1.f - point.z / depth);
        return {center + scale * point.x, center + scale * point.y};
    }

    CardVector Ray(float x, float y) const { return rayRight * x + rayDown * y + eye * -1.f; }

    bool FacePoint(float x, float y, float& u, float& v) const {
        const float qx = (x - center) / (half * fit);
        const float qy = (y - center) / (half * fit);
        const auto ray = Ray(qx, qy);
        if (eye.z <= faceHeight || ray.z >= -1.e-6f) return false;
        const float t = (faceHeight - eye.z) / ray.z;
        u = eye.x + t * ray.x;
        v = eye.y + t * ray.y;
        return true;
    }

    Point OtherSide(Point p) const {
        return {peerA * p.x + peerB * p.y, peerB * p.x - peerA * p.y};
    }

    POINT Corner(float x, float y) const {
        const auto p = Project(x, y);
        return {LONG(std::lround(p.x)), LONG(std::lround(p.y))};
    }

private:
    static float RestFit(const CardBasis& pose) {
        float extent = 1.f;
        for (float x : {-1.f, 1.f}) for (float y : {-1.f, 1.f})
        for (float z : {-faceHeight, faceHeight}) {
            const auto p = pose.Transform({x, y, z});
            extent = std::max(extent, std::max(std::abs(p.x), std::abs(p.y)) / (1.f - p.z / depth));
        }
        // Constant room for the diagonal silhouette of the slab's thin edge.
        return .991f / extent;
    }

    float DepthLimit(const CardBasis& hover, const CardBasis& turn, float limit) const {
        // Fit the projected corners by adjusting perspective only. For each
        // edge of the viewport the limit is linear in the depth weight.
        for (float x : {-1.f, 1.f}) for (float y : {-1.f, 1.f})
        for (float z : {-faceHeight, faceHeight}) {
            const auto rotated = turn.Transform({x, y, z});
            const auto plane = hover.Transform({rotated.x, rotated.y, 0.f});
            const auto axis = hover.normal * rotated.z;
            for (float side : {-fit, fit}) {
                const float xChange = side * axis.x + axis.z / depth;
                const float yChange = side * axis.y + axis.z / depth;
                if (xChange > 0.f) {
                    limit = std::min(limit, (1.f - side * plane.x - plane.z / depth) / xChange);
                }
                if (yChange > 0.f) {
                    limit = std::min(limit, (1.f - side * plane.y - plane.z / depth) / yChange);
                }
            }
        }
        return limit;
    }
};
