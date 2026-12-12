// chess.smd in C, line for line, to compare the two fairly.
//
//     gcc -O2 -mwindows Demo\chess.c Demo\raylib.dll -o Demo\chess_c.exe
//     chess_c [black] [time ms]       play in a window
// Built without -mwindows it has a console too, for these:
//     chess_c text       chess_c bench      chess_c perft
//
// See chess.smd for how everything works; the comments here are short.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#define EMPTY 0
#define OFF 7
#define PAWN 1
#define KNIGHT 2
#define BISHOP 3
#define ROOK 4
#define QUEEN 5
#define KING 6
#define BLACK 8

#define WHITE_SIDE 0
#define BLACK_SIDE 1

#define INF 1000000
#define MATE 100000
#define MAX_PLY 64
#define MAX_MOVES 256
#define TT_SIZE 1048576
#define HIST_SIZE 1024

#define CAPTURE 1
#define EN_PASSANT 2
#define CASTLE 4
#define DOUBLE 8

typedef long long i64;
typedef uint64_t u64;

// ---- the position ----

static int board[120];
static int side, castle, ep, half;
static u64 key;
static int kings[2];

static u64 hist_key[HIST_SIZE];
static int hist_move[HIST_SIZE];
static int hist_taken[HIST_SIZE];
static int hist_castle[HIST_SIZE];
static int hist_ep[HIST_SIZE];
static int hist_half[HIST_SIZE];
static int hply;

static int moves[MAX_PLY * MAX_MOVES];
static int order[MAX_PLY * MAX_MOVES];
static int castle_keep[120];

// ---- hashing ----

static u64 z_piece[16 * 120];
static u64 z_castle[16];
static u64 z_ep[120];
static u64 z_side;
static u64 seed = 0x9E3779B97F4A7C15ULL;

static u64 next_random(void)
{
    u64 x = seed;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    seed = x;
    return x;
}

// From kernel32 (windows.h would clash with raylib's names).
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(i64* f);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(i64* t);

static i64 time_ms(void)
{
    i64 f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return t * 1000 / f;
}

static void setup_tables(void)
{
    for (int i = 0; i < 16 * 120; i++) z_piece[i] = next_random();
    for (int i = 0; i < 16; i++) z_castle[i] = next_random();
    for (int i = 0; i < 120; i++) z_ep[i] = next_random();
    z_side = next_random();
    for (int i = 0; i < 120; i++) castle_keep[i] = 15;
    castle_keep[95] = 15 - 3;
    castle_keep[98] = 15 - 1;
    castle_keep[91] = 15 - 2;
    castle_keep[25] = 15 - 12;
    castle_keep[28] = 15 - 4;
    castle_keep[21] = 15 - 8;
}

static u64 full_key(void)
{
    u64 k = 0;
    for (int sq = 0; sq < 120; sq++)
    {
        int p = board[sq];
        if (p != EMPTY && p != OFF) k ^= z_piece[p * 120 + sq];
    }
    k ^= z_castle[castle];
    if (ep != 0) k ^= z_ep[ep];
    if (side == BLACK_SIDE) k ^= z_side;
    return k;
}

// ---- reading a position (FEN) ----

static int piece_of(int c)
{
    switch (c)
    {
    case 'P': return PAWN;
    case 'N': return KNIGHT;
    case 'B': return BISHOP;
    case 'R': return ROOK;
    case 'Q': return QUEEN;
    case 'K': return KING;
    case 'p': return PAWN + BLACK;
    case 'n': return KNIGHT + BLACK;
    case 'b': return BISHOP + BLACK;
    case 'r': return ROOK + BLACK;
    case 'q': return QUEEN + BLACK;
    case 'k': return KING + BLACK;
    default: return EMPTY;
    }
}

static int square(int row, int file) { return 21 + row * 10 + file; }

static void load_fen(const char* fen)
{
    int len = (int)strlen(fen);
    for (int i = 0; i < 120; i++) board[i] = OFF;
    for (int row = 0; row < 8; row++)
        for (int file = 0; file < 8; file++)
            board[square(row, file)] = EMPTY;
    int i = 0, row = 0, file = 0;
    while (i < len && fen[i] != ' ')
    {
        int c = fen[i];
        if (c == '/')
        {
            row++;
            file = 0;
        }
        else if (c >= '1' && c <= '8')
        {
            file += c - '0';
        }
        else
        {
            int p = piece_of(c);
            board[square(row, file)] = p;
            if (p == KING) kings[0] = square(row, file);
            if (p == KING + BLACK) kings[1] = square(row, file);
            file++;
        }
        i++;
    }
    i++;
    side = (i < len && fen[i] == 'b') ? BLACK_SIDE : WHITE_SIDE;
    i += 2;
    castle = 0;
    while (i < len && fen[i] != ' ')
    {
        int c = fen[i];
        if (c == 'K') castle |= 1;
        if (c == 'Q') castle |= 2;
        if (c == 'k') castle |= 4;
        if (c == 'q') castle |= 8;
        i++;
    }
    i++;
    ep = 0;
    if (i + 1 < len && fen[i] != '-') ep = square(8 - (fen[i + 1] - '0'), fen[i] - 'a');
    half = 0;
    hply = 0;
    key = full_key();
}

// ---- which squares are attacked ----

static const int knight_jumps[8] = {-21, -19, -12, -8, 8, 12, 19, 21};
static const int king_steps[8] = {-11, -10, -9, -1, 1, 9, 10, 11};
static const int bishop_dirs[4] = {-11, -9, 9, 11};
static const int rook_dirs[4] = {-10, -1, 1, 10};

static int attacked(int sq, int by)
{
    int them = by * BLACK;
    if (by == WHITE_SIDE)
    {
        if (board[sq + 9] == PAWN || board[sq + 11] == PAWN) return 1;
    }
    else
    {
        if (board[sq - 9] == PAWN + BLACK || board[sq - 11] == PAWN + BLACK) return 1;
    }
    for (int k = 0; k < 8; k++)
        if (board[sq + knight_jumps[k]] == KNIGHT + them) return 1;
    for (int k = 0; k < 8; k++)
        if (board[sq + king_steps[k]] == KING + them) return 1;
    for (int k = 0; k < 4; k++)
    {
        int d = bishop_dirs[k];
        int at = sq + d;
        while (board[at] == EMPTY) at += d;
        int p = board[at];
        if (p == BISHOP + them || p == QUEEN + them) return 1;
    }
    for (int k = 0; k < 4; k++)
    {
        int d = rook_dirs[k];
        int at = sq + d;
        while (board[at] == EMPTY) at += d;
        int p = board[at];
        if (p == ROOK + them || p == QUEEN + them) return 1;
    }
    return 0;
}

static int in_check(void) { return attacked(kings[side], 1 - side); }

// The square of a piece giving check to the side to move, or 0.
static int checker(void)
{
    int sq = kings[side];
    int them = (1 - side) * BLACK;
    int ahead = side == WHITE_SIDE ? -10 : 10;
    if (board[sq + ahead - 1] == PAWN + them) return sq + ahead - 1;
    if (board[sq + ahead + 1] == PAWN + them) return sq + ahead + 1;
    for (int k = 0; k < 8; k++)
        if (board[sq + knight_jumps[k]] == KNIGHT + them) return sq + knight_jumps[k];
    for (int k = 0; k < 8; k++)
    {
        int d = king_steps[k];
        int at = sq + d;
        while (board[at] == EMPTY) at += d;
        int p = board[at];
        int diagonal = d == -11 || d == -9 || d == 9 || d == 11;
        int slider = diagonal ? BISHOP : ROOK;
        if (p == slider + them || p == QUEEN + them) return at;
        if (at == sq + d && p == KING + them) return at;
    }
    return 0;
}

// ---- making moves ----

static int move_from(int m) { return m & 127; }
static int move_to(int m) { return (m >> 7) & 127; }
static int move_promo(int m) { return (m >> 14) & 7; }
static int move_kind(int m) { return (m >> 17) & 15; }
static int new_move(int from, int to, int promo, int kind) { return from | (to << 7) | (promo << 14) | (kind << 17); }
static int side_of(int p) { return p >> 3; }

static void lift(int sq)
{
    key ^= z_piece[board[sq] * 120 + sq];
    board[sq] = EMPTY;
}

static void put(int sq, int p)
{
    board[sq] = p;
    key ^= z_piece[p * 120 + sq];
}

static void unmake(void);

static int make(int m)
{
    int from = move_from(m);
    int to = move_to(m);
    int kind = move_kind(m);
    int p = board[from];
    hist_key[hply] = key;
    hist_move[hply] = m;
    hist_taken[hply] = board[to];
    hist_castle[hply] = castle;
    hist_ep[hply] = ep;
    hist_half[hply] = half;
    hply++;

    half++;
    if ((p & 7) == PAWN || board[to] != EMPTY) half = 0;
    if (board[to] != EMPTY) lift(to);
    lift(from);
    int promo = move_promo(m);
    if (promo != 0) put(to, promo + side * BLACK);
    else put(to, p);
    if (kind & EN_PASSANT)
    {
        int behind = side == WHITE_SIDE ? to + 10 : to - 10;
        lift(behind);
    }
    if (kind & CASTLE)
    {
        if (to == 97)
        {
            lift(98);
            put(96, ROOK);
        }
        else if (to == 93)
        {
            lift(91);
            put(94, ROOK);
        }
        else if (to == 27)
        {
            lift(28);
            put(26, ROOK + BLACK);
        }
        else
        {
            lift(21);
            put(24, ROOK + BLACK);
        }
    }
    if ((p & 7) == KING) kings[side] = to;

    key ^= z_castle[castle];
    castle = castle & castle_keep[from] & castle_keep[to];
    key ^= z_castle[castle];
    if (ep != 0) key ^= z_ep[ep];
    ep = 0;
    if (kind & DOUBLE)
    {
        ep = (from + to) / 2;
        key ^= z_ep[ep];
    }
    side = 1 - side;
    key ^= z_side;

    if (attacked(kings[1 - side], side))
    {
        unmake();
        return 0;
    }
    return 1;
}

static void unmake(void)
{
    hply--;
    int m = hist_move[hply];
    side = 1 - side;
    int from = move_from(m);
    int to = move_to(m);
    int kind = move_kind(m);
    int p = board[to];
    if (move_promo(m) != 0) p = PAWN + side * BLACK;
    board[from] = p;
    board[to] = hist_taken[hply];
    if (kind & EN_PASSANT)
    {
        if (side == WHITE_SIDE) board[to + 10] = PAWN + BLACK;
        else board[to - 10] = PAWN;
    }
    if (kind & CASTLE)
    {
        if (to == 97)
        {
            board[96] = EMPTY;
            board[98] = ROOK;
        }
        else if (to == 93)
        {
            board[94] = EMPTY;
            board[91] = ROOK;
        }
        else if (to == 27)
        {
            board[26] = EMPTY;
            board[28] = ROOK + BLACK;
        }
        else
        {
            board[24] = EMPTY;
            board[21] = ROOK + BLACK;
        }
    }
    if ((p & 7) == KING) kings[side] = from;
    key = hist_key[hply];
    castle = hist_castle[hply];
    ep = hist_ep[hply];
    half = hist_half[hply];
}

// ---- finding moves ----

static int found, base;

static void add_move(int m)
{
    moves[base + found] = m;
    found++;
}

static void add_pawn(int from, int to, int kind, int last)
{
    if (last)
    {
        add_move(new_move(from, to, QUEEN, kind));
        add_move(new_move(from, to, ROOK, kind));
        add_move(new_move(from, to, BISHOP, kind));
        add_move(new_move(from, to, KNIGHT, kind));
    }
    else
    {
        add_move(new_move(from, to, 0, kind));
    }
}

static void pawn_take(int sq, int to, int last)
{
    int q = board[to];
    if (q != EMPTY && q != OFF && side_of(q) != side) add_pawn(sq, to, CAPTURE, last);
    else if (to == ep && ep != 0) add_move(new_move(sq, to, 0, CAPTURE | EN_PASSANT));
}

static void gen_castles(void)
{
    int them = 1 - side;
    if (side == WHITE_SIDE)
    {
        if ((castle & 1) && board[96] == EMPTY && board[97] == EMPTY &&
            !attacked(95, them) && !attacked(96, them) && !attacked(97, them))
            add_move(new_move(95, 97, 0, CASTLE));
        if ((castle & 2) && board[94] == EMPTY && board[93] == EMPTY && board[92] == EMPTY &&
            !attacked(95, them) && !attacked(94, them) && !attacked(93, them))
            add_move(new_move(95, 93, 0, CASTLE));
    }
    else
    {
        if ((castle & 4) && board[26] == EMPTY && board[27] == EMPTY &&
            !attacked(25, them) && !attacked(26, them) && !attacked(27, them))
            add_move(new_move(25, 27, 0, CASTLE));
        if ((castle & 8) && board[24] == EMPTY && board[23] == EMPTY && board[22] == EMPTY &&
            !attacked(25, them) && !attacked(24, them) && !attacked(23, them))
            add_move(new_move(25, 23, 0, CASTLE));
    }
}

static int gen_moves(int ply, int only_captures)
{
    found = 0;
    base = ply * MAX_MOVES;
    int up = side == WHITE_SIDE ? -10 : 10;
    int start_row = side == WHITE_SIDE ? 6 : 1;
    int last_row = side == WHITE_SIDE ? 0 : 7;
    for (int sq = 21; sq < 99; sq++)
    {
        int p = board[sq];
        if (p == EMPTY || p == OFF || side_of(p) != side) continue;
        int kind = p & 7;
        if (kind == PAWN)
        {
            int one = sq + up;
            int row = (one - 21) / 10;
            int last = row == last_row;
            if (board[one] == EMPTY && (!only_captures || last))
            {
                add_pawn(sq, one, 0, last);
                int two = one + up;
                if ((sq - 21) / 10 == start_row && board[two] == EMPTY && !only_captures)
                    add_move(new_move(sq, two, 0, DOUBLE));
            }
            pawn_take(sq, sq + up - 1, last);
            pawn_take(sq, sq + up + 1, last);
        }
        else if (kind == KNIGHT || kind == KING)
        {
            const int* steps = kind == KNIGHT ? knight_jumps : king_steps;
            for (int k = 0; k < 8; k++)
            {
                int to = sq + steps[k];
                int q = board[to];
                if (q == EMPTY)
                {
                    if (!only_captures) add_move(new_move(sq, to, 0, 0));
                }
                else if (q != OFF && side_of(q) != side)
                {
                    add_move(new_move(sq, to, 0, CAPTURE));
                }
            }
        }
        else
        {
            for (int k = 0; k < 8; k++)
            {
                int d = king_steps[k];
                int diagonal = d == -11 || d == -9 || d == 9 || d == 11;
                if ((kind == BISHOP && !diagonal) || (kind == ROOK && diagonal)) continue;
                int to = sq + d;
                while (board[to] == EMPTY)
                {
                    if (!only_captures) add_move(new_move(sq, to, 0, 0));
                    to += d;
                }
                int q = board[to];
                if (q != OFF && side_of(q) != side) add_move(new_move(sq, to, 0, CAPTURE));
            }
        }
    }
    if (!only_captures) gen_castles();
    return found;
}

// ---- perft ----

static i64 perft(int depth, int ply)
{
    if (depth == 0) return 1;
    int n = gen_moves(ply, 0);
    i64 total = 0;
    for (int i = 0; i < n; i++)
    {
        if (make(moves[ply * MAX_MOVES + i]))
        {
            total += perft(depth - 1, ply + 1);
            unmake();
        }
    }
    return total;
}

// ---- how good a position looks ----

static const int value[7] = {0, 100, 320, 330, 500, 900, 0};

static const int pawn_t[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
    50, 50, 50, 50, 50, 50, 50, 50,
    10, 10, 20, 30, 30, 20, 10, 10,
     5,  5, 10, 25, 25, 10,  5,  5,
     0,  0,  0, 20, 20,  0,  0,  0,
     5, -5,-10,  0,  0,-10, -5,  5,
     5, 10, 10,-20,-20, 10, 10,  5,
     0,  0,  0,  0,  0,  0,  0,  0};
static const int knight_t[64] = {
   -50,-40,-30,-30,-30,-30,-40,-50,
   -40,-20,  0,  0,  0,  0,-20,-40,
   -30,  0, 10, 15, 15, 10,  0,-30,
   -30,  5, 15, 20, 20, 15,  5,-30,
   -30,  0, 15, 20, 20, 15,  0,-30,
   -30,  5, 10, 15, 15, 10,  5,-30,
   -40,-20,  0,  5,  5,  0,-20,-40,
   -50,-40,-30,-30,-30,-30,-40,-50};
static const int bishop_t[64] = {
   -20,-10,-10,-10,-10,-10,-10,-20,
   -10,  0,  0,  0,  0,  0,  0,-10,
   -10,  0,  5, 10, 10,  5,  0,-10,
   -10,  5,  5, 10, 10,  5,  5,-10,
   -10,  0, 10, 10, 10, 10,  0,-10,
   -10, 10, 10, 10, 10, 10, 10,-10,
   -10,  5,  0,  0,  0,  0,  5,-10,
   -20,-10,-10,-10,-10,-10,-10,-20};
static const int rook_t[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
     5, 10, 10, 10, 10, 10, 10,  5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
     0,  0,  0,  5,  5,  0,  0,  0};
static const int queen_t[64] = {
   -20,-10,-10, -5, -5,-10,-10,-20,
   -10,  0,  0,  0,  0,  0,  0,-10,
   -10,  0,  5,  5,  5,  5,  0,-10,
    -5,  0,  5,  5,  5,  5,  0, -5,
     0,  0,  5,  5,  5,  5,  0, -5,
   -10,  5,  5,  5,  5,  5,  0,-10,
   -10,  0,  5,  0,  0,  0,  0,-10,
   -20,-10,-10, -5, -5,-10,-10,-20};
static const int king_t[64] = {
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -20,-30,-30,-40,-40,-30,-30,-20,
   -10,-20,-20,-20,-20,-20,-20,-10,
    20, 20,  0,  0,  0,  0, 20, 20,
    20, 30, 10,  0,  0, 10, 30, 20};

static int table[6 * 64];

static void setup_eval(void)
{
    for (int i = 0; i < 64; i++)
    {
        table[i] = pawn_t[i];
        table[64 + i] = knight_t[i];
        table[128 + i] = bishop_t[i];
        table[192 + i] = rook_t[i];
        table[256 + i] = queen_t[i];
        table[320 + i] = king_t[i];
    }
}

static int evaluate(void)
{
    int score = 0;
    for (int row = 0; row < 8; row++)
    {
        for (int file = 0; file < 8; file++)
        {
            int p = board[21 + row * 10 + file];
            if (p == EMPTY) continue;
            int kind = p & 7;
            if (p < BLACK) score += value[kind] + table[(kind - 1) * 64 + row * 8 + file];
            else score -= value[kind] + table[(kind - 1) * 64 + (7 - row) * 8 + file];
        }
    }
    return side == WHITE_SIDE ? score : -score;
}

// ---- the search ----

static u64 tt_key[TT_SIZE];
static i64 tt_data[TT_SIZE];
#define TT_EXACT 1
#define TT_LOWER 2
#define TT_UPPER 3

static int killers[MAX_PLY * 2];
static i64 nodes;
static int stop;
static i64 time_limit, time_start;
static int root_best;

static int score_to_tt(int score, int ply)
{
    if (score > MATE - 1000) return score + ply;
    if (score < -MATE + 1000) return score - ply;
    return score;
}

static int score_from_tt(int score, int ply)
{
    if (score > MATE - 1000) return score - ply;
    if (score < -MATE + 1000) return score + ply;
    return score;
}

static int repeated(void)
{
    int i = hply - 2;
    int first = hply - half;
    while (i >= first && i >= 0)
    {
        if (hist_key[i] == key) return 1;
        i -= 2;
    }
    return 0;
}

static void score_moves(int ply, int n, int best)
{
    int at = ply * MAX_MOVES;
    for (int i = 0; i < n; i++)
    {
        int m = moves[at + i];
        int s = 0;
        if (m == best)
        {
            s = 1000000;
        }
        else if (move_kind(m) & CAPTURE)
        {
            int victim = (move_kind(m) & EN_PASSANT) ? PAWN : board[move_to(m)] & 7;
            int attacker = board[move_from(m)] & 7;
            s = 100000 + victim * 10 - attacker;
        }
        else if (move_promo(m) != 0)
        {
            s = 90000 + move_promo(m);
        }
        else if (m == killers[ply * 2])
        {
            s = 80000;
        }
        else if (m == killers[ply * 2 + 1])
        {
            s = 70000;
        }
        order[at + i] = s;
    }
}

static int pick(int ply, int i, int n)
{
    int at = ply * MAX_MOVES;
    int top = i;
    for (int j = i + 1; j < n; j++)
        if (order[at + j] > order[at + top]) top = j;
    int m = moves[at + top];
    moves[at + top] = moves[at + i];
    moves[at + i] = m;
    int s = order[at + top];
    order[at + top] = order[at + i];
    order[at + i] = s;
    return m;
}

static void check_time(void)
{
    if (time_limit > 0 && (nodes & 2047) == 0 && time_ms() - time_start >= time_limit) stop = 1;
}

static int quiesce(int alpha, int beta, int ply)
{
    nodes++;
    check_time();
    int stand = evaluate();
    if (stand >= beta) return stand;
    if (stand > alpha) alpha = stand;
    if (ply >= MAX_PLY - 1) return stand;
    int n = gen_moves(ply, 1);
    score_moves(ply, n, 0);
    for (int i = 0; i < n; i++)
    {
        int m = pick(ply, i, n);
        if (!make(m)) continue;
        int score = -quiesce(-beta, -alpha, ply + 1);
        unmake();
        if (stop) return 0;
        if (score >= beta) return score;
        if (score > alpha) alpha = score;
    }
    return alpha;
}

static int search(int depth, int alpha, int beta, int ply)
{
    int alpha_in = alpha;
    if (ply > 0 && (half >= 100 || repeated())) return 0;
    int check = in_check();
    if (check) depth++;
    if (depth <= 0 || ply >= MAX_PLY - 1) return quiesce(alpha, beta, ply);
    nodes++;
    check_time();

    int slot = (int)(key & (TT_SIZE - 1));
    int best_move = 0;
    if (tt_key[slot] == key)
    {
        i64 data = tt_data[slot];
        best_move = (int)(data & 2097151);
        int tt_depth = (int)((data >> 21) & 127);
        int kind = (int)((data >> 28) & 3);
        int score = score_from_tt((int)((data >> 30) - INF), ply);
        if (ply > 0 && tt_depth >= depth)
        {
            if (kind == TT_EXACT) return score;
            if (kind == TT_LOWER && score >= beta) return score;
            if (kind == TT_UPPER && score <= alpha) return score;
        }
    }

    int n = gen_moves(ply, 0);
    score_moves(ply, n, best_move);
    int legal = 0;
    int best = -INF;
    best_move = 0;
    for (int i = 0; i < n; i++)
    {
        int m = pick(ply, i, n);
        if (!make(m)) continue;
        legal++;
        int score = -search(depth - 1, -beta, -alpha, ply + 1);
        unmake();
        if (stop) return 0;
        if (score > best)
        {
            best = score;
            best_move = m;
            if (ply == 0) root_best = m;
        }
        if (score > alpha) alpha = score;
        if (alpha >= beta)
        {
            if ((move_kind(m) & CAPTURE) == 0 && m != killers[ply * 2])
            {
                killers[ply * 2 + 1] = killers[ply * 2];
                killers[ply * 2] = m;
            }
            break;
        }
    }
    if (legal == 0) return check ? -MATE + ply : 0;

    int kind = TT_EXACT;
    if (best <= alpha_in) kind = TT_UPPER;
    else if (best >= beta) kind = TT_LOWER;
    tt_key[slot] = key;
    tt_data[slot] = best_move | ((i64)depth << 21) | ((i64)kind << 28) | ((i64)(score_to_tt(best, ply) + INF) << 30);
    return best;
}

static void clear_search(void)
{
    memset(tt_key, 0, sizeof tt_key);
    memset(tt_data, 0, sizeof tt_data);
    memset(killers, 0, sizeof killers);
}

static const char* move_text(int m);

static int think(int max_depth, i64 ms, int show)
{
    nodes = 0;
    stop = 0;
    time_limit = ms;
    time_start = time_ms();
    int best = 0;
    for (int depth = 1; depth <= max_depth; depth++)
    {
        root_best = 0;
        int score = search(depth, -INF, INF, 0);
        if (stop) break;
        best = root_best;
        if (show)
        {
            i64 took = time_ms() - time_start;
            printf("  depth %d  score %d  nodes %lld  %lld ms  best %s\n", depth, score, nodes, took, move_text(best));
        }
        if (score > MATE - 1000 || score < -MATE + 1000) break;
    }
    return best;
}

// ---- moves as text ----

static const char* move_text(int m)
{
    static char t[8];
    int from = move_from(m), to = move_to(m);
    t[0] = (char)('a' + (from - 21) % 10);
    t[1] = (char)('0' + 8 - (from - 21) / 10);
    t[2] = (char)('a' + (to - 21) % 10);
    t[3] = (char)('0' + 8 - (to - 21) / 10);
    t[4] = 0;
    int promo = move_promo(m);
    if (promo) t[4] = " pnbrq"[promo], t[5] = 0;
    return t;
}

static const char* piece_name(int p)
{
    switch (p & 7)
    {
    case PAWN: return "pawn";
    case KNIGHT: return "knight";
    case BISHOP: return "bishop";
    case ROOK: return "rook";
    case QUEEN: return "queen";
    default: return "king";
    }
}

static int find_move(const char* text)
{
    int n = gen_moves(0, 0);
    for (int i = 0; i < n; i++)
    {
        int m = moves[i];
        char t[8];
        strcpy(t, move_text(m));
        char q[80];
        snprintf(q, sizeof q, "%sq", text);
        if (strcmp(t, text) == 0 || (move_promo(m) == QUEEN && strcmp(t, q) == 0))
        {
            if (make(m))
            {
                unmake();
                return m;
            }
        }
    }
    return 0;
}

static int legal_count(void)
{
    int n = gen_moves(0, 0);
    int count = 0;
    for (int i = 0; i < n; i++)
    {
        if (make(moves[i]))
        {
            count++;
            unmake();
        }
    }
    return count;
}

static int too_little(void)
{
    int minors = 0;
    for (int sq = 21; sq < 99; sq++)
    {
        int kind = board[sq] & 7;
        if (board[sq] == OFF || kind == EMPTY || kind == KING) continue;
        if (kind == KNIGHT || kind == BISHOP) minors++;
        else return 0;
    }
    return minors <= 1;
}

static int times_seen(void)
{
    int count = 1;
    for (int i = hply - 2; i >= 0; i -= 2)
        if (hist_key[i] == key) count++;
    return count;
}

static void show_board(void)
{
    const char* letters = ".PNBRQK..pnbrqk";
    printf("\n");
    for (int row = 0; row < 8; row++)
    {
        printf("  %d  ", 8 - row);
        for (int file = 0; file < 8; file++) printf("%c ", letters[board[square(row, file)]]);
        printf("\n");
    }
    printf("\n     a b c d e f g h\n\n");
}

static const char* game_over(void)
{
    if (legal_count() == 0)
    {
        if (in_check()) return side == WHITE_SIDE ? "checkmate: black wins" : "checkmate: white wins";
        return "stalemate: a draw";
    }
    if (half >= 100) return "fifty moves with no capture or pawn move: a draw";
    if (times_seen() >= 3) return "the same position three times: a draw";
    if (too_little()) return "neither side can mate: a draw";
    return "";
}

static const char* START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

static void play(int you, i64 ms)
{
    load_fen(START);
    printf("You play %s. Type moves like e2e4 (e7e8n to make a knight), or quit.\n", you == WHITE_SIDE ? "white" : "black");
    for (;;)
    {
        show_board();
        const char* result = game_over();
        if (result[0])
        {
            printf("%s\n", result);
            return;
        }
        if (side == you)
        {
            printf("your move: ");
            fflush(stdout);
            char line[64];
            if (!fgets(line, sizeof line, stdin)) return;
            line[strcspn(line, " \r\n")] = 0;
            if (strcmp(line, "quit") == 0) return;
            int m = find_move(line);
            if (m == 0)
            {
                printf("that is not a legal move here\n");
                continue;
            }
            make(m);
        }
        else
        {
            printf("thinking...\n");
            clear_search();
            int m = think(MAX_PLY - 4, ms, 1);
            printf("I play %s\n", move_text(m));
            make(m);
        }
    }
}

// ---- playing in a window ----
//
// raylib, from raylib.dll. Only what is used here, declared as raylib.h
// does (that header is not needed).

typedef struct { unsigned char r, g, b, a; } Color;
typedef struct { float x, y; } Vector2;
typedef struct { unsigned int id; int width, height, mipmaps, format; } Texture;
typedef struct { int base_size, glyph_count, glyph_padding; Texture texture; void* recs; void* glyphs; } Font;

void InitWindow(int width, int height, const char* title);
void CloseWindow(void);
bool WindowShouldClose(void);
void SetTargetFPS(int fps);
void BeginDrawing(void);
void EndDrawing(void);
void ClearBackground(Color color);
void DrawRectangle(int x, int y, int width, int height, Color color);
void DrawCircle(int x, int y, float radius, Color color);
void DrawCircleLines(int x, int y, float radius, Color color);
void DrawText(const char* text, int x, int y, int size, Color color);
int MeasureText(const char* text, int size);
bool IsKeyPressed(int key);
bool IsMouseButtonPressed(int button);
int GetMouseX(void);
int GetMouseY(void);
int* LoadCodepoints(const char* text, int* count);
Font LoadFontEx(const char* file, int size, int* codepoints, int count);
void DrawTextCodepoint(Font font, int codepoint, Vector2 pos, float size, Color color);
void SetTextureFilter(Texture texture, int filter);

#define CELL 80
#define BAR 48

static Color rgb(int r, int g, int b) { return (Color){(unsigned char)r, (unsigned char)g, (unsigned char)b, 255}; }
static Color rgba(int r, int g, int b, int a) { return (Color){(unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a}; }

static Color light, dark, tint, pick_tint, check_tint, dot;

static int cell_x(int sq, int you)
{
    int file = (sq - 21) % 10;
    return you == WHITE_SIDE ? file * CELL : (7 - file) * CELL;
}

static int cell_y(int sq, int you)
{
    int row = (sq - 21) / 10;
    return you == WHITE_SIDE ? row * CELL : (7 - row) * CELL;
}

static int square_at(int x, int y, int you)
{
    if (x < 0 || y < 0 || x >= 8 * CELL || y >= 8 * CELL) return 0;
    int file = x / CELL;
    int row = y / CELL;
    if (you == BLACK_SIDE)
    {
        file = 7 - file;
        row = 7 - row;
    }
    return square(row, file);
}

#define GLYPH_SIZE 84
static Font font;

static void load_pieces(void)
{
    int count = 0;
    int* points = LoadCodepoints("♔♕♖♗♘♙♚♛♜♝♞♟", &count);
    font = LoadFontEx("C:/Windows/Fonts/seguisym.ttf", GLYPH_SIZE, points, count);
    SetTextureFilter(font.texture, 1);
}

static void draw_piece(int p, int x, int y)
{
    int kind = p & 7;
    int solid = 0x265A + (6 - kind);
    int outline = 0x2654 + (6 - kind);
    Vector2 at = {(float)(x + 4), (float)(y - 4)};
    Vector2 shadow = {(float)(x + 6), (float)(y - 1)};
    DrawTextCodepoint(font, solid, shadow, GLYPH_SIZE, rgba(0, 0, 0, 60));
    if (p < BLACK)
    {
        DrawTextCodepoint(font, solid, at, GLYPH_SIZE, rgb(250, 250, 245));
        DrawTextCodepoint(font, outline, at, GLYPH_SIZE, rgb(30, 30, 30));
    }
    else
    {
        DrawTextCodepoint(font, solid, at, GLYPH_SIZE, rgb(30, 30, 30));
    }
}

// Every legal move from one square, into out; gives how many.
static int moves_from(int from, int* out)
{
    int n = gen_moves(0, 0);
    int list[MAX_MOVES];
    for (int i = 0; i < n; i++) list[i] = moves[i];
    int count = 0;
    for (int i = 0; i < n; i++)
    {
        int m = list[i];
        if (move_from(m) == from && (move_promo(m) == 0 || move_promo(m) == QUEEN) && make(m))
        {
            unmake();
            out[count++] = m;
        }
    }
    return count;
}

static void draw_all(int you, int picked, const int* targets, int n_targets, int last, const char* status)
{
    BeginDrawing();
    ClearBackground(rgb(30, 30, 34));
    for (int row = 0; row < 8; row++)
    {
        for (int file = 0; file < 8; file++)
        {
            int sq = square(row, file);
            int x = cell_x(sq, you);
            int y = cell_y(sq, you);
            int is_light = (row + file) % 2 == 0;
            DrawRectangle(x, y, CELL, CELL, is_light ? light : dark);
            if (last != 0 && (sq == move_from(last) || sq == move_to(last))) DrawRectangle(x, y, CELL, CELL, tint);
            if (sq == picked) DrawRectangle(x, y, CELL, CELL, pick_tint);
            int p = board[sq];
            if (((p & 7) == KING && side_of(p) == side && in_check()) || (sq == checker() && sq != 0)) DrawRectangle(x, y, CELL, CELL, check_tint);
            Color label = is_light ? dark : light;
            if (y == 7 * CELL)
            {
                char t[2] = {(char)('a' + file), 0};
                DrawText(t, x + CELL - 14, y + CELL - 20, 16, label);
            }
            if (x == 0)
            {
                char t[2] = {(char)('0' + 8 - row), 0};
                DrawText(t, x + 4, y + 4, 16, label);
            }
            if (p != EMPTY) draw_piece(p, x, y);
        }
    }
    for (int i = 0; i < n_targets; i++)
    {
        int to = move_to(targets[i]);
        int cx = cell_x(to, you) + CELL / 2;
        int cy = cell_y(to, you) + CELL / 2;
        if (board[to] == EMPTY)
        {
            DrawCircle(cx, cy, 12.0f, dot);
        }
        else
        {
            DrawCircleLines(cx, cy, 36.0f, dot);
            DrawCircleLines(cx, cy, 37.0f, dot);
        }
    }
    DrawText(status, 14, 8 * CELL + 14, 22, rgb(245, 245, 245));
    const char* keys = "N new game   F swap sides";
    DrawText(keys, 8 * CELL - MeasureText(keys, 16) - 14, 8 * CELL + 18, 16, rgb(130, 130, 130));
    EndDrawing();
}

static void play_window(int you, i64 ms)
{
    light = rgb(240, 217, 181);
    dark = rgb(181, 136, 99);
    tint = rgba(255, 230, 70, 110);
    pick_tint = rgba(80, 160, 255, 120);
    check_tint = rgba(230, 40, 40, 150);
    dot = rgba(30, 30, 30, 90);
    InitWindow(8 * CELL, 8 * CELL + BAR, "C chess");
    SetTargetFPS(60);
    load_pieces();
    load_fen(START);
    int picked = 0;
    int targets[MAX_MOVES];
    int n_targets = 0;
    int last = 0;
    const char* result = "";
    int thinking = 0;
    while (!WindowShouldClose())
    {
        if (IsKeyPressed('N'))
        {
            load_fen(START);
            picked = 0;
            n_targets = 0;
            last = 0;
            result = "";
        }
        if (IsKeyPressed('F'))
        {
            you = 1 - you;
            picked = 0;
            n_targets = 0;
        }
        if (!result[0]) result = game_over();

        if (!result[0] && side != you)
        {
            if (thinking)
            {
                clear_search();
                int m = think(MAX_PLY - 4, ms, 0);
                make(m);
                last = m;
                thinking = 0;
                continue;
            }
            thinking = 1;
        }
        else if (!result[0] && IsMouseButtonPressed(0))
        {
            int sq = square_at(GetMouseX(), GetMouseY(), you);
            int moved = 0;
            for (int i = 0; i < n_targets; i++)
            {
                if (move_to(targets[i]) == sq)
                {
                    make(targets[i]);
                    last = targets[i];
                    moved = 1;
                }
            }
            picked = 0;
            n_targets = 0;
            if (!moved && sq != 0 && board[sq] != EMPTY && side_of(board[sq]) == you)
            {
                picked = sq;
                n_targets = moves_from(sq, targets);
            }
        }

        char status[128];
        if (result[0]) snprintf(status, sizeof status, "%s   (N for a new game)", result);
        else if (side != you) snprintf(status, sizeof status, "Thinking...");
        else if (in_check())
        {
            int from = checker();
            char where[8];
            strcpy(where, move_text(from | (from << 7)));
            where[2] = 0;
            snprintf(status, sizeof status, "Check from the %s on %s!", piece_name(board[from]), where);
        }
        else snprintf(status, sizeof status, "Your move (%s)", you == WHITE_SIDE ? "white" : "black");
        draw_all(you, picked, targets, n_targets, last, status);
    }
    CloseWindow();
}

// ---- checking and timing ----

static const char* perft_fens[6] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10"};
static const int perft_depths[6] = {5, 4, 5, 4, 4, 4};
static const i64 perft_counts[6] = {4865609, 4085603, 674624, 422333, 2103487, 3894594};

static const char* check_fens[12] = {
    "k3r3/8/8/8/8/8/4R3/4K3 w - - 0 1",
    "k3r3/8/8/8/8/8/8/4K3 w - - 0 1",
    "k3r3/8/8/8/4p3/8/8/4K3 w - - 0 1",
    "k7/8/8/b7/8/8/3N4/4K3 w - - 0 1",
    "k7/8/8/b7/8/8/8/4K3 w - - 0 1",
    "k7/8/8/8/8/8/8/4KB1q w - - 0 1",
    "k7/8/8/8/8/8/8/4K2q w - - 0 1",
    "k7/8/8/8/8/3n4/8/4K3 w - - 0 1",
    "k7/8/8/8/8/4n3/8/4K3 w - - 0 1",
    "4k3/4r3/8/8/8/8/8/K3R3 b - - 0 1",
    "4k3/8/8/8/8/8/8/K3R3 b - - 0 1",
    "4k3/3P4/8/8/8/8/8/K7 b - - 0 1"};
static const int check_answers[12] = {0, 1, 0, 0, 1, 0, 1, 1, 0, 0, 1, 1};

static int checks_all(void)
{
    int all_right = 1;
    for (int i = 0; i < 12; i++)
    {
        load_fen(check_fens[i]);
        int right = in_check() == check_answers[i] && (checker() != 0) == check_answers[i];
        if (!right)
        {
            all_right = 0;
            printf("check test %d: WRONG (%s)\n", i + 1, check_fens[i]);
        }
    }
    printf("check tests: %s\n", all_right ? "all right" : "SOME WRONG");
    return all_right;
}

static void perft_all(void)
{
    checks_all();
    int all_right = 1;
    i64 t0 = time_ms();
    i64 total = 0;
    for (int i = 0; i < 6; i++)
    {
        load_fen(perft_fens[i]);
        i64 n = perft(perft_depths[i], 0);
        total += n;
        int right = n == perft_counts[i];
        if (!right) all_right = 0;
        if (right) printf("position %d, depth %d: %lld right\n", i + 1, perft_depths[i], n);
        else printf("position %d, depth %d: %lld WRONG, should be %lld\n", i + 1, perft_depths[i], n, perft_counts[i]);
    }
    i64 took = time_ms() - t0;
    printf("%s: %lld positions in %lld ms\n", all_right ? "all right" : "SOME WRONG", total, took);
}

static const char* bench_fens[4] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"};
#define BENCH_DEPTH 7

static void bench(void)
{
    i64 total = 0;
    i64 t0 = time_ms();
    for (int i = 0; i < 4; i++)
    {
        load_fen(bench_fens[i]);
        clear_search();
        int m = think(BENCH_DEPTH, 0, 0);
        total += nodes;
        printf("best %s  nodes %lld\n", move_text(m), nodes);
    }
    i64 took = time_ms() - t0;
    if (took < 1) took = 1;
    printf("depth %d: %lld nodes in %lld ms, %lld thousand nodes a second\n", BENCH_DEPTH, total, took, total / took);
}

int main(int argc, char** argv)
{
    setup_tables();
    setup_eval();
    int you = WHITE_SIDE;
    int text = 0;
    i64 ms = 2000;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "perft") == 0)
        {
            perft_all();
            return 0;
        }
        if (strcmp(argv[i], "bench") == 0)
        {
            bench();
            return 0;
        }
        if (strcmp(argv[i], "text") == 0) text = 1;
        if (strcmp(argv[i], "black") == 0) you = BLACK_SIDE;
        if (strcmp(argv[i], "time") == 0 && i + 1 < argc) ms = atoll(argv[++i]);
    }
    if (text) play(you, ms);
    else play_window(you, ms);
    return 0;
}
