#pragma once
#include <algorithm>

namespace miau {
// Physical proportions shared by the case and the 120 mm CD.
struct SceneLayout {
    float scale, caseX, caseY, discX, discY;
    static SceneLayout Fit(int width, int height) {
        if (width >= height * 1.15f) {
            const float scale = std::max(0.01f, std::min(width / 330.0f, height / 165.0f));
            return {scale, width * 0.5f - 75 * scale, height * 0.5f,
                    width * 0.5f + 85 * scale, height * 0.5f};
        }
        const float scale = std::max(0.01f, std::min(width / 185.0f, height / 305.0f));
        return {scale, width * 0.5f, height * 0.5f - 72 * scale,
                width * 0.5f, height * 0.5f + 77 * scale};
    }
};
}
