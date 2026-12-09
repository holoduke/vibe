# A .mesh text file written IN PARTS (2026-12-04): "x.mesh", then "x.2.mesh", "x.3.mesh" ... - a new
# part begins at a group's start once the part being written has passed LIMIT bytes, so no model
# file of the repository is over the host's 50 MB advice. The game reads the parts as one model
# (src/game/mesh_pack.h "cooked models"; meshpack::read_any). Parts of an earlier, larger write
# that this write no longer needs are deleted - a stale part would be read as more of the model.
#
#   import sys, os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mesh'))
#   from mesh_parts import MeshParts
#   with MeshParts(path) as f:
#       f.group(name, triangles)      # before the group's lines: writes "mesh <name> <triangles>"
#       f.write(line)                 # as a file's write
#
# An existing file is cut the same way by tools/mesh/split_mesh.pl.
import os
import shutil

LIMIT = 40 * 1024 * 1024


def part_path(path, part):
    if part <= 1:
        return path
    stem, ext = os.path.splitext(path)
    return '%s.%d%s' % (stem, part, ext)


class MeshParts:
    def __init__(self, path, limit=LIMIT):
        self.path, self.limit, self.part, self.size = path, limit, 1, 0
        self.f = open(path, 'w', newline='\n')

    def group(self, name, triangles):
        if self.size > self.limit:
            self.f.close()
            self.part += 1
            self.size = 0
            self.f = open(part_path(self.path, self.part), 'w', newline='\n')
        self.write('mesh %s %d\n' % (name, triangles))

    def write(self, text):
        self.f.write(text)
        self.size += len(text)

    def close(self):
        self.f.close()
        # A model in parts SAYS HOW MANY in its first line ("parts <n>", src/game/mesh_pack.h): a part that
        # goes missing later is then reported by the game and refused by the tests, not read as a smaller model.
        if self.part > 1:
            tmp = self.path + '.tmp'
            with open(tmp, 'w', newline='\n') as o, open(self.path, 'r', newline='\n') as i:
                o.write('parts %d\n' % self.part)
                shutil.copyfileobj(i, o, 1 << 22)
            os.replace(tmp, self.path)
        k = self.part + 1
        while os.path.exists(part_path(self.path, k)):
            os.remove(part_path(self.path, k))
            k += 1

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()
