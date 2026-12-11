#pragma once
// NavTreeRules.h - which folders of the navigation tree its right-click menu may cut, copy or delete. The menu
// had no Delete at all (forum #43, asked in the disk-usage view, where the tree is the easy way to reach a folder).
//
// Only a subfolder opened below something else: a folder under a drive, under a pinned folder or under a cloud
// folder. Never the entries themselves (a drive, a pinned folder, Dropbox / OneDrive, the Recycle Bin, "This PC"),
// a section header, an FTP node, or a place that is not a folder on disk: a slip there would take a whole pinned
// folder or cloud folder away. Whether the delete engine takes the path at all (drive and share roots never) is
// asked separately (TransferManager::IsDeleteRefused).
//
// Header-only (neither build script has a file to add).
#include "Types.h"
#include <cstddef>
#include <vector>

namespace Explorer2 {

inline bool NavTreeNodeIsSubfolder(const std::vector<TreeNode>& nodes, size_t index) {
    if (index >= nodes.size()) return false;
    const TreeNode& n = nodes[index];
    if (n.isHeader || n.isDrive || n.isFtpNode || n.path.empty() || IsVirtualFolder(n.path)) return false;
    // The node it was opened below: the nearest one above it that is less indented
    for (size_t i = index; i-- > 0;) {
        if (nodes[i].indent < n.indent) return !nodes[i].isHeader && !nodes[i].path.empty() && !IsVirtualFolder(nodes[i].path);
    }
    return false;   // a top entry of its own (a cloud folder)
}

} // namespace Explorer2
