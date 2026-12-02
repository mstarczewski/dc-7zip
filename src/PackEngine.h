#pragma once

#include "SevenZipStreams.h"
#include "wcxplugin.h"

#include <string>
#include <vector>

class PackEngine {
public:
    // Pack or update files into `packedFile` (creates new archive if absent,
    // or updates existing archive in-place via atomic temp-file swap).
    // Fully supports adding/replacing files in encrypted & solid archives!
    static int packFiles(const std::string& packedFile,
                         const std::string& subPath,
                         const std::string& srcPath,
                         const std::vector<std::string>& addList,
                         int flags,
                         ProgressFn progress);

    // Delete matching entries (supports exact paths, directories, and wildcards
    // such as "dir/*.*") from an existing archive, preserving encryption.
    static int deleteFiles(const std::string& packedFile,
                           const std::vector<std::string>& deleteList,
                           ProgressFn progress);
};
