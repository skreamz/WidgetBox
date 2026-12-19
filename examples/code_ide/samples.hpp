#pragma once
// The code IDE's bundled project: the files of "Starfall", a small invented space shooter, compiled
// in as string literals (nothing is read from disk). Each file is short but written to look like
// real code, so every lexer has something to colour.

#include <span>
#include <string_view>

namespace code_ide {

struct Sample {
    std::string_view path;    ///< the project path, "src/game.cpp"
    std::string_view source;  ///< the text; empty for a file the IDE cannot show (art, sounds)
};

/// Every file of the project tree, folders implied by the paths, in tree order (folders first).
std::span<const Sample> samples();

/// The sample whose path or file name is `name` ("src/game.cpp" or "game.cpp"); null when none.
const Sample* findSample(std::string_view name);

/// The file name part of a path ("game.cpp").
std::string_view fileName(std::string_view path);

}  // namespace code_ide
