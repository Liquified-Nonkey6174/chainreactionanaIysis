# Tools

Both tools use exactly the same rules as `index.html`.

## `solve.c`: exact solver (forward search)

Proves who wins from the opening by searching to the end of the game, with a
cache of solved positions.

```bash
gcc -O3 -march=native -o solve tools/solve.c
./solve 4        # 4x4: first player wins (opening in a centre cell), ~3.5 min
```

5×5 is out of its reach: its cache fills up long before the first opening is
resolved.

## `layers.cpp`: reachable-position counter (layer by layer)

Every move adds exactly one dot, so positions fall into layers by total dot
count, and a position with *k* dots can only lead to positions with *k*+1.
This tool generates every reachable position layer by layer, from 6 dots
(both openings placed) upward. Rotations and reflections count as one
position. It writes each layer to disk.

That answers "how big is the game?", and the layer files are what a backward
(retrograde) solve would work from. Solve the top layer, then each layer below
it from the one above: a position wins if any move reaches a position the
opponent loses (or wipes them out), and loses if every move reaches a position
the opponent wins.

```bash
g++ -O3 -march=native -fopenmp -o layers tools/layers.cpp
./layers 5 --mem 12 --dir /data/cr5          # RAM to use, where to write
```

- `--mem GB` sets the RAM for de-duplication. If a layer doesn't fit, it's
  split into more hash partitions automatically, so less RAM means slower,
  never a crash.
- Disk holds two layers at a time, at `ceil(3·SIZE²/8)` bytes per position
  (10 bytes on 5×5). Add `--keep` to keep every layer, which a backward solve
  needs.
- Progress goes to `DIR/stats.csv`, one line per layer. Re-running the same
  command resumes after the last finished layer.
- `--threads T` and `--max-layer K` are optional.
