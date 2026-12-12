# Chess demo

A chess program written in Smolder that you can play against. It also
comes as a C version (`chess.c`), written line for line the same way:
the same window, the same pieces and the same engine math, so the two
search exactly the same positions, pick the same moves, and can be
compared fairly.

## Play

From the `Programming Language` folder, with the compiler that is there
(`.\smolder.exe`, not an older one on the PATH):

```bash
.\smolder.exe --speed --window Demo\chess.smd -o Demo\chess.exe
gcc -O2 -mwindows Demo\chess.c Demo\raylib.dll -o Demo\chess_c.exe
Demo\chess.exe              # you play white, in a window
Demo\chess.exe black        # you play black
Demo\chess.exe time 5000    # let it think 5 seconds a move (2 by default)
Demo\chess_c.exe            # the C version: the same window, the same engine
```

Build `chess.exe` first: it copies `raylib.dll` into Demo, which the C
build links to. Keep the three together.

The pieces are the chess symbols (♔ to ♟) of the Segoe UI Symbol font
that comes with Windows. Click one of your pieces: the squares it can go to get a dot. Then
click one of them. The last move is tinted, and a king in check turns
red. The line under the board says whose move it is, check, and the
result. N starts a new game and F swaps sides. A pawn reaching the last
row becomes a queen.

Built without `--window`, the program has a console too. You can play
there by typing moves (`chess text`, then moves like `e2e4`, or `e7e8n`
for a knight), and run the checks below (`chess perft`, `chess bench`).

All the rules are there: castling (not out of, through or into check),
en passant, promotion, check, checkmate, stalemate, the fifty-move rule,
threefold repetition and too little material to mate.

## How it chooses a move

- **Looking ahead (minimax).** It tries every move, then every reply,
  and so on. At the end of each line it scores the position. It assumes
  you will always pick the reply that is worst for it, and plays the
  move whose worst outcome is best.
- **Alpha-beta.** Once one of your replies shows a move is worse than a
  move it already has, it stops looking at that move. With good move
  order this cuts the tree to roughly its square root, so it sees about
  twice as deep in the same time.
- **Move order.** The best move from the last search goes first, then
  captures (taking the biggest piece with the smallest), then
  promotions, then "killer" moves that refuted other lines at the same
  depth.
- **Position table.** The same position often comes up through
  different move orders. Each position has a 64-bit hash (Zobrist
  hashing), and a table of a million entries remembers its best move and
  score, so the position isn't searched again.
- **Deepening a step at a time.** It searches 1 move deep, then 2, then
  3, until the time runs out. Each pass puts the best moves first for
  the next one.
- **Quiet positions only.** At the end of a line it keeps playing
  captures until none are left, so it doesn't stop in the middle of an
  exchange. When in check it looks one move further.
- **The score.** Material (pawn 100, knight 320, bishop 330, rook 500,
  queen 900) plus a table for each piece of good and bad squares.

## Checking the rules: perft

`chess perft` counts every position a few moves ahead from six standard
test positions and compares the counts with the known ones. A single
wrong rule (a missed en passant, castling out of check, a bad
promotion) would give a wrong number. All six are right, in every build:

| Position | Depth | Positions |
|---|---|---|
| Start | 5 | 4,865,609 |
| "Kiwipete" | 4 | 4,085,603 |
| Endgame with en passant | 5 | 674,624 |
| Promotions and checks | 4 | 422,333 |
| Tricky middle game | 4 | 2,103,487 |
| Quiet middle game | 4 | 3,894,594 |

## Smolder against C

`chess bench` searches four positions to depth 7. Every build searches
exactly the same 5,684,417 positions and picks the same moves (e2e4,
e2a6, c3d5, b4f4), so the times compare like for like. Best of three
runs:

| Build | Search (depth 7) | Positions a second | Perft (16 million) |
|---|---|---|---|
| Smolder | 3236 ms | 1.76 million | 2086 ms |
| `smolder --speed` | 1407 ms | 4.04 million | 660 ms |
| `smolder --native` | 1403 ms | 4.05 million | 666 ms |
| `gcc -O2` | 1278 ms | 4.45 million | 565 ms |

```bash
.\smolder.exe Demo\chess.smd -o Demo\chess_lite.exe
.\smolder.exe --speed Demo\chess.smd -o Demo\chess_speed.exe
.\smolder.exe --native Demo\chess.smd -o Demo\chess_native.exe
gcc -O2 Demo\chess.c Demo\raylib.dll -o Demo\chess_c_console.exe
Demo\chess_speed.exe bench
Demo\chess_c_console.exe bench
```

The speed build is within about 10% of gcc. The plain build needs no
compiler other than Smolder itself and is about 2.5 times slower.
