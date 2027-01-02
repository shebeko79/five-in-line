# claude_gpu

GPU proof that X wins five-in-line on an unbounded board. The file map, build commands and results are in README.md.

## Code style

The rules apply to all the code of the project (`src/`, `tools/`, scripts), not to `build/` and the rest of the repository.
Readability must not cost performance: after a change in a hot path (`src/vcf.h`, `src/vct.h`, `src/gpu.cu`) measure the speed, see "Checks".

1. **Headers hold declarations.** Classes stay in `.h`, functions longer than a few lines go to `.cpp`.
   Exception: code shared by CPU and GPU (`HD` functions in `vcf.h`, `vct.h`) stays in the header, it has to be inlined on both sides.

2. **No code written in one line.** One statement per line; the body of `if`, `for`, a function or a lambda goes on its own lines.
   A function with a single short `return` may stay on one line. The format is set by `.clang-format`.

3. **Constants are named explicitly.** A literal is fine if it is used in one place only and its meaning is clear there.
   ```cpp
   static constexpr int LANES = 512;  // good
   u16 passwin = 0xffff;              // bad
   u16 passWin = NO_CELL;             // good
   ```

4. **An enum is used as an enum, not as a number.**
   ```cpp
   u8 kind;    // bad
   Kind kind;  // good; `enum Kind : u8` keeps the size
   ```

5. **The narrower the scope, the shorter the name.**
   ```cpp
   for (int y = 0; y + 4 < BOARD_SIZE; y++)  // good: usual name of a coordinate
   for (int d = 0; d < 4; d++)               // fine: direction
   for (int c = 0; c < 2; c++)               // fine: colour
   for (int i = 0; i < 5; i++)               // good: usual name of an index
   Pns::P, Pns::g, Pns::N, Pns::tt           // bad: too short for members
   Pns::params, Pns::gpu, Pns::nodes         // good
   void expand(Lane &Z, int lane)            // bad: Z suggests nothing
   void expand(Lane &lane, int laneIndex)    // good
   ```

6. **One variable per declaration**, above all when the variables mean different things.

7. **Long functions have comments in English** that say what each block does. All the comments in the code are in English.

8. **`switch` is preferred to chains of `?:`** unless performance requires otherwise. A single simple `?:` is fine.
   ```cpp
   // bad
   u32 w = d == 0 ? b.b[c][y] >> i : d == 1 ? b.b[c][y + i] : d == 2 ? b.b[c][y + i] >> i : b.b[c][y + i] << i;
   // good: a function with switch (d), see cells_to_starts in src/vcf.h
   ```

Naming in use: `CamelCase` types, `UPPER_CASE` constants and enum values, `camelCase` variables and members, `snake_case` functions.

## Checks

- A change that must not alter the behaviour: compare runs with `OMP_NUM_THREADS=1 solver -cpu -la 1 -wk 0 -s -t 200 -b 32 -o out.txt <key>` before and after it.
  They are deterministic: the dump must be identical byte for byte, and so must `state`, `nodes`, `exp` in the report. Keys: `bench/all.txt`, lines 1-13 take seconds each.
- GPU speed: `tput_pool ../dump/f5_gpu_complete.txt 2000 200000 12288 128` (GTX 1660 Ti: about 31 Mn/s).
- CPU speed: time of the same deterministic runs. With MSVC `window_bits` in `vcf.h` must not return a struct: that made the search twice slower.
- Every new dump goes through `tools/verify.cpp`. It must share no code with the solver.

## Do not touch

- `f5_complete.txt`, `f5_gpu_complete.txt`, `f5_gpu_vast.txt` in `../dump/` are finished proofs, `build/open*` is saved search progress: never overwrite them in tests.
- Private SSH keys stay in the `.ssh` folder of the user profile: never copy them into the repository.
- `tools/drive.py` parses the output of `src/pns_report.cpp`: change them together.
