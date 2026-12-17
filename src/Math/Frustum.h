#pragma once

#include "Plane.h"

#include <array>

struct Frustum
{
    std::array<Plane, 6> planes;

    static Frustum fromMatrix(const glm::mat4& clipFromSpace)
    {
        const auto rows = glm::transpose(clipFromSpace);
        // Vulkan clips to 0 <= z <= w. Reversed Z swaps which end is near.
        return fromRows(rows, rows[2], rows[3] - rows[2]);
    }

    // Positive view depths in a perspective projection where clip.w = -view.z.
    static Frustum fromSlice(const glm::mat4& clipFromSpace, float nearDepth, float farDepth)
    {
        const auto rows = glm::transpose(clipFromSpace);
        const glm::vec4 w(0, 0, 0, 1);
        return fromRows(rows, rows[3] - nearDepth * w, farDepth * w - rows[3]);
    }

    // Conservative culling: reject only if one plane excludes the whole box.
    bool intersects(const Aabb& bounds) const
    {
        for (const auto& plane : planes)
            if (plane.outside(bounds))
                return false;
        return true;
    }

  private:
    static Frustum fromRows(const glm::mat4& rows, glm::vec4 z0, glm::vec4 z1)
    {
        return {{Plane(rows[3] + rows[0]), Plane(rows[3] - rows[0]), Plane(rows[3] + rows[1]),
                 Plane(rows[3] - rows[1]), Plane(z0), Plane(z1)}};
    }
};
