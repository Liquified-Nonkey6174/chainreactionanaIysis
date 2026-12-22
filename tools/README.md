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

### Results so far (`tools/results/`)

Counts are reachable positions, with rotations and reflections merged. They
were measured on 4 cores, 15 GB RAM and 60 GB disk.

| | 4×4 (complete) | 5×5 (layers 6–28) |
|---|---|---|
| Positions counted | 2.45 × 10⁹ | 1.3 × 10⁹ |
| Peak layer | 35 dots: 2.85 × 10⁸ | not reached; still ×2.2 per dot at 28 |
| Time | 46 min | 15 min |

The 5×5 extrapolation, from fitting the 4×4 curve shape and from the reachable
share of all arrangements, is a peak around 51–54 dots of 10¹³–10¹⁵ positions,
and **10¹⁴–10¹⁶ reachable positions in total**. At 10 bytes each that's about
1–100 PB, and thousands of core-years to generate and solve. A full backward
solve of 5×5 is therefore not practical.

A hybrid is more realistic, as checkers was solved in 2007: a forward proof
search (like `solve.c`) with a large disk-backed cache, plus a table for the
high-dot endgame layers. Every arrangement with 70+ dots fits in ~150 GB at
2 bits each (symmetry-reduced), with no enumeration needed. The 4×4 proof
stored about 2% of the reachable positions. At the same share, 5×5 would need
10¹²–10¹⁴ positions (10–1000 TB). Proofs usually get proportionally smaller on
bigger boards, so the real number may be lower, but that's unmeasured. Treat it
as a large research-scale project, not a weekend run.
