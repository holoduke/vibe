# split_mesh.pl <file.mesh> [limit MB, default 40]
# Cuts a .mesh text file into parts at group starts ("mesh <name> <triangles>" lines): the file
# itself keeps the first part, "x.2.mesh", "x.3.mesh" ... get the rest, each begun once the part
# before it has passed the limit. The game reads the parts as one model (src/game/mesh_pack.h
# "cooked models"). The same rule as tools/mesh/mesh_parts.py, for a file that exists already.
# A file under the limit is left alone. Run from the repository's root:
#   perl tools/mesh/split_mesh.pl assets/rocket/site.mesh
use strict; use warnings;
my ($path, $mb) = @ARGV;
die "usage: split_mesh.pl <file.mesh> [limit MB]\n" unless $path;
my $limit = ($mb || 40) * 1024 * 1024;
if (-s $path <= $limit) { print "$path: under the limit, left alone\n"; exit 0; }
(my $stem = $path) =~ s/\.mesh$// or die "not a .mesh file\n";
open(my $in, '<:raw', $path) or die "$path: $!";
my $tmp = "$path.part1.tmp";
open(my $out, '>:raw', $tmp) or die;
my ($part, $size) = (1, 0);
my @made = ($tmp);
while (my $line = <$in>) {
    if ($size > $limit && $line =~ /^mesh /) {
        close $out;
        ++$part; $size = 0;
        my $f = "$stem.$part.mesh";
        open($out, '>:raw', $f) or die "$f: $!";
        push @made, $f;
    }
    print $out $line;
    $size += length($line);
}
close $out; close $in;
rename($tmp, $path) or die "rename: $!";
for (my $k = $part + 1; -e "$stem.$k.mesh"; ++$k) { unlink "$stem.$k.mesh"; }
print "$path: $part parts\n";
