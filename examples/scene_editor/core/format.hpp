#pragma once

#include <expected>
#include <filesystem>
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
/// fresh node's are written. Only a Panel has children. The root's geometry is not written.
std::string writeScene(const Scene& scene);
/// The same format for a fragment: the header, then the given nodes (and their subtrees) at
/// depth 0.
std::string writeNodes(std::span<const Node* const> nodes);

/// Reads a whole scene: one root Panel, whose children follow. The root fills the design area
/// (Stretch, no insets) whatever geometry its line gives. Nothing is returned on error.
std::expected<Scene, FormatError> readScene(std::string_view text);
/// Reads a fragment: any number of depth-0 nodes. The nodes have id 0 and no parent.
std::expected<std::vector<std::unique_ptr<Node>>, FormatError> readNodes(std::string_view text);

/// The file a UTF-8 path names. The editor's paths are UTF-8 everywhere; on Windows a narrow
/// path given to a file stream would be read in the ANSI code page instead.
std::filesystem::path filePath(std::string_view utf8Path);
/// Writes `bytes` to the file a UTF-8 path names, replacing it. False when it cannot be written.
bool writeFileBytes(std::string_view utf8Path, std::string_view bytes);

}  // namespace scene_editor
