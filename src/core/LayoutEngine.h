#pragma once

#include "Scene.h"

#include <unordered_map>
#include <vector>

namespace pureclone {

enum class AlignMode {
    Left,
    Right,
    Top,
    Bottom,
    CenterH,
    CenterV,
};

enum class DistributeMode {
    Horizontal,
    Vertical,
};

enum class ArrangeMode {
    OptimalPack,    // MaxRects tight bin-packing (PureRef Ctrl+Shift+P)
    ByName,
    ByAddition,
    BySize,
    Grid,
    Stack,
};

enum class NormalizeMode {
    Height,
    Width,
    Size,   // Equalize area / bounding diagonal
    Scale,  // Reset scale to 1.0
};

struct ItemTransformSnapshot {
    ItemId id = kInvalidItemId;
    Transform2D transform;
};

class LayoutEngine {
public:
    static std::vector<ItemTransformSnapshot> snapshot(const Scene& scene,
                                                       const std::vector<ItemId>& ids);
    static void applySnapshot(Scene& scene, const std::vector<ItemTransformSnapshot>& snap);

    // Compute new transforms for the given items (does NOT mutate scene directly — caller wraps in UndoCommand!)
    static std::vector<ItemTransformSnapshot> arrange(const Scene& scene,
                                                      const std::vector<ItemId>& ids,
                                                      ArrangeMode mode,
                                                      double padding = 12.0);

    static std::vector<ItemTransformSnapshot> align(const Scene& scene,
                                                    const std::vector<ItemId>& ids,
                                                    AlignMode mode);

    static std::vector<ItemTransformSnapshot> distribute(const Scene& scene,
                                                         const std::vector<ItemId>& ids,
                                                         DistributeMode mode);

    static std::vector<ItemTransformSnapshot> normalize(const Scene& scene,
                                                        const std::vector<ItemId>& ids,
                                                        NormalizeMode mode);
};

} // namespace pureclone
