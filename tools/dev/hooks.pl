#!/usr/bin/perl
# hooks.pl - writes docs/HOOKS.md: the one table of the game's VIBE_* environment hooks.
#
#   perl tools/dev/hooks.pl            write the table again (run it after adding or removing a hook)
#   perl tools/dev/hooks.pl --check    exit 1 and name what differs when the table is not up to date
#
# A hook is a whole string literal "VIBE_<CAPITALS, DIGITS, _>" anywhere under src/ (the same rule
# as tests/test_hooks.cpp, which fails while a name is missing from the table or left over in it).
# Per hook: the files that read it (the one with the most reads first) and what the code says about
# it - the comment on the first line that reads it, else a comment line just above that names it. So: say what
# a hook does in a comment ON the line that reads it, and the table has it.
#
# ONLY COMMITTED OR STAGED CODE MAKES A ROW (2026-12-05): the files are git's (`git ls-files src`) and a file that
# differs from the index is read as it is in the index (`git show :<file>`). The tree is shared: a table written while
# another session had hooks in uncommitted code named them, and the test failed in every clean checkout. A hook that
# is only in uncommitted code (a changed or untracked file) still gets its row, its file marked "(not committed yet)";
# tests/test_hooks.cpp does not count such a row as "read nowhere".
use strict; use warnings; use File::Basename;
my $root = dirname(__FILE__) . "/../.."; chdir $root or die "no project root";
my $check = grep { $_ eq "--check" } @ARGV;
my (%files, %what, %pending);
my $want = qr/\.(cpp|h|hpp|inl)$/;
my @tracked = grep { /$want/ } split /\0/, `git ls-files -z -- src`;
my %changed = map { $_ => 1 } split /\0/, `git diff -z --name-only -- src`;
my @untracked = grep { /$want/ } split /\0/, `git ls-files -z --others --exclude-standard -- src`;
die "hooks.pl: git found no files under src/" unless @tracked;
sub lines_of { my ($f, $index) = @_; my @l;
  if ($index) { open my $p, "-|:raw", "git", "show", ":$f" or return (); @l = <$p>; close $p; }
  else { open my $fh, "<:raw", $f or return (); @l = <$fh>; close $fh; }
  return @l; }
sub scan { my ($f, $l, $into) = @_;
  (my $short = $f) =~ s{^src/}{};
  for my $i (0 .. $#$l) {
    my $line = $l->[$i];
    while ($line =~ /"(VIBE_[A-Z0-9_]+)"/g) {
      my $n = $1; $into->{$n}{$short}++;
      next if defined $what{$n} && $what{$n} ne "";
      my $w = "";
      if ($line =~ m{//\s*(.+?)\s*$}) { $w = $1; }
      elsif ($i > 0 && $l->[$i-1] =~ m{^\s*//\s*(.*\b$n\b.*?)\s*$}) { $w = $1; }
      $w =~ s/[\r\n]//g; $w =~ s/\|/\//g; $w =~ s/^\((.*)\)$/$1/;
      $w = substr($w, 0, 157) . "..." if length($w) > 160;
      $what{$n} = $w;
    }
  }
}
for my $f (sort @tracked) { my @l = lines_of($f, $changed{$f}); scan($f, \@l, \%files); }
# (what only the uncommitted code reads: a row marked so, never a row of the committed table)
my %work; my %what_committed = %what;
for my $f (sort(@untracked, grep { $changed{$_} } @tracked)) { my @l = lines_of($f, 0); scan($f, \@l, \%work); }
for my $n (keys %work) { next if $files{$n}; $files{$n} = $work{$n}; $pending{$n} = 1; }
for my $n (keys %what) { $what{$n} = $what_committed{$n} // "" unless $pending{$n}; }
my %told;      # the first section of docs/ARCHITECTURE.md that names the hook
if (open my $fh, "<:raw", "docs/ARCHITECTURE.md") {
  my $head = "";
  while (my $line = <$fh>) {
    if ($line =~ /^#{2,3} (.+?)\s*$/) { $head = $1; $head =~ s/\|/\//g; next; }
    while ($line =~ /\b(VIBE_[A-Z0-9_]+)\b/g) { $told{$1} //= $head; }
  }
  close $fh;
}
my $out = "# The `VIBE_*` environment hooks\n\n"
  . "Written by `perl tools/dev/hooks.pl` from the code - do not edit by hand. A hook is an environment variable the game\n"
  . "reads (tests, measurements, opt-outs): `VIBE_X=1 build/vibe.exe`, or `VAR=val` among the extras of `tools/dev/run.sh`.\n"
  . "\"What the code says\" is the comment on the line that reads the hook; an empty cell means nobody wrote one - open the\n"
  . "file. The dated rounds in `docs/ARCHITECTURE.md` tell the story behind most of them (search the name there).\n"
  . "`tests/test_hooks.cpp` fails while this table and the code name different hooks.\n\n"
  . scalar(keys %files) . " hooks.\n\n| Hook | Read in (`src/`) | What the code says | Told in `ARCHITECTURE.md` under |\n|---|---|---|---|\n";
for my $n (sort keys %files) {
  my @f = sort { $files{$n}{$b} <=> $files{$n}{$a} || $a cmp $b } keys %{ $files{$n} };
  my $fl = join(", ", map { "`$_`" } @f[0 .. ($#f > 2 ? 2 : $#f)]); $fl .= " +" . (@f - 3) if @f > 3;
  $fl = "(not committed yet) $fl" if $pending{$n};
  $out .= "| `$n` | $fl | " . ($what{$n} // "") . " | " . ($told{$n} // "") . " |\n";
}
if ($check) {
  open my $fh, "<:raw", "docs/HOOKS.md" or do { print "docs/HOOKS.md is missing: perl tools/dev/hooks.pl\n"; exit 1 };
  local $/; my $have = <$fh>; close $fh;
  if ($have ne $out) { print "docs/HOOKS.md is out of date: perl tools/dev/hooks.pl\n"; exit 1 }
  print "docs/HOOKS.md is up to date (" . scalar(keys %files) . " hooks)\n"; exit 0;
}
open my $o, ">:raw", "docs/HOOKS.md" or die; print $o $out; close $o;
print "docs/HOOKS.md: " . scalar(keys %files) . " hooks, " . scalar(grep { ($what{$_} // "") eq "" } keys %files) . " without a comment\n";
