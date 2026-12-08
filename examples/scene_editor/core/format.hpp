#pragma once

#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/scene.hpp"

namespace scene_editor {

/// Why text is not a scene: a 1-based line number and what is wrong there.
struct FormatError {
    int line = 0;
    std::string message;
};

/// The .wbscene text of a scene: `wbscene 1`, then one node per line, two spaces of indentation
/// per depth. A node line is `<Type> "<name>" key=value ...`; only values that differ from a
/// fresh node's are written.
std::string writeScene(const Scene& scene);
/// The same format for a fragment: the header, then the given nodes (and their subtrees) at depth 0.
std::string writeNodes(std::span<const Node* const> nodes);

/// Reads a whole scene: one root Panel, whose children follow. Nothing is returned on error.
std::expected<Scene, FormatError> readScene(std::string_view text);
/// Reads a fragment: any number of depth-0 nodes. The nodes have id 0 and no parent.
std::expected<std::vector<std::unique_ptr<Node>>, FormatError> readNodes(std::string_view text);

}  // namespace scene_editor
