/* SPDX-License-Identifier: Apache-2.0 */
/* The tilt maze: a maze made fresh for each level, and a ball that rolls
 * where the watch is tipped. Whole numbers only: a cell is W_MAZE_ONE units
 * wide, speeds are units per second, tilt is in thousandths of g. */
#include "w_priv.h"

#define ONE W_MAZE_ONE
#define N_MAX W_MAZE_MAX

/* A ball on a board under real gravity, as near as a child can still steer.
 * A steel ball on a 10 degree slope would cross this 27 mm board in a fifth
 * of a second; nobody could play that. This one crosses a cell in about a
 * fifth of a second at 10 degrees, which reads as weight: it starts at once,
 * runs into the walls with a knock, and stops when the board is level.
 *
 * The first two tunings were far too gentle (2.5 cells a second at 10
 * degrees, a thirtieth of real): a parent, on the watch, twice: "as if the ball
 * is rolling in outer space". Speed at a held tilt, in cells a second: 2 at
 * 5 degrees, 5 at 10, 8 at 15, 12 (the most) from 22 up; two thirds of
 * it is there in 0.2 s. Two kinds of friction: drag that grows with speed, and a steady
 * rolling resistance that stops a slow ball dead and holds a ball still
 * until the tilt passes about 1.5 degrees. */
#define ACCEL 220       /* cells per second squared for each g of tilt */
#define FRICTION 50     /* tenths per second of speed lost to drag */
#define ROLL (3 * ONE)  /* rolling resistance: units per second lost each second, whatever the speed */
#define SPEED_MAX (12 * ONE)
#define DEAD_MG 12      /* a wrist is never perfectly still: this much tilt is none, and is taken off the rest */
#define TILT_MAX_MG 600
#define SUBSTEP 40      /* the most the ball moves between wall checks */
#define BOUNCE_PCT 30   /* speed kept when it strikes a wall */
#define HIT_SPEED (ONE * 3)

static uint32_t next(w_maze_t *m)
{
    uint32_t x = m->rng ? m->rng : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rng = x;
    return x;
}

static int pick(w_maze_t *m, int n)
{
    return n <= 1 ? 0 : (int)(((uint64_t)next(m) * (uint32_t)n) >> 32);
}

int w_maze_cells(int level)
{
    /* No finer than 7: on a 27 mm board smaller cells are too small to see. */
    return level <= 2 ? 5 : level <= 5 ? 6 : 7;
}

int w_maze_hole_count(int level)
{
    if (level <= 1) {
        return 0;
    }
    return level >= 8 ? 7 : level;
}

/* Holes that sit on the way to the goal: she has to roll round them, along a
 * wall. The first levels have none. */
static int holes_on_path(int level)
{
    return level <= 3 ? 0 : level <= 4 ? 1 : level <= 6 ? 2 : 3;
}

bool w_maze_open(const w_maze_t *m, int x, int y, int dir)
{
    const int n = m->n;
    switch (dir) {
    case W_DIR_RIGHT: return x + 1 < n && !(m->wall[y][x] & 1);
    case W_DIR_LEFT: return x > 0 && !(m->wall[y][x - 1] & 1);
    case W_DIR_DOWN: return y + 1 < n && !(m->wall[y][x] & 2);
    default: return y > 0 && !(m->wall[y - 1][x] & 2);
    }
}

static void knock(w_maze_t *m, int x, int y, int dir)
{
    switch (dir) {
    case W_DIR_RIGHT: m->wall[y][x] &= (uint8_t)~1u; break;
    case W_DIR_LEFT: m->wall[y][x - 1] &= (uint8_t)~1u; break;
    case W_DIR_DOWN: m->wall[y][x] &= (uint8_t)~2u; break;
    default: m->wall[y - 1][x] &= (uint8_t)~2u; break;
    }
}

static const int8_t DX[4] = { 0, 1, 0, -1 }; /* W_DIR_UP, RIGHT, DOWN, LEFT */
static const int8_t DY[4] = { -1, 0, 1, 0 };

/* Steps from the start to every cell; from[] is the cell before it. */
static void distances(const w_maze_t *m, uint8_t dist[N_MAX * N_MAX], uint8_t from[N_MAX * N_MAX])
{
    const int n = m->n;
    uint8_t queue[N_MAX * N_MAX];
    int head = 0, tail = 0;
    memset(dist, 0xFF, N_MAX * N_MAX);
    dist[0] = 0;
    from[0] = 0;
    queue[tail++] = 0;
    while (head < tail) {
        const int c = queue[head++];
        const int x = c % n, y = c / n;
        for (int d = 0; d < 4; d++) {
            const int to = (y + DY[d]) * n + x + DX[d];
            if (w_maze_open(m, x, y, d) && dist[to] == 0xFF) {
                dist[to] = (uint8_t)(dist[c] + 1);
                from[to] = (uint8_t)c;
                queue[tail++] = (uint8_t)to;
            }
        }
    }
}

int w_maze_path(const w_maze_t *m, uint8_t *cells, int max)
{
    const int n = m->n;
    uint8_t dist[N_MAX * N_MAX], from[N_MAX * N_MAX];
    distances(m, dist, from);
    int c = m->goal_y * n + m->goal_x;
    const int len = dist[c] + 1;
    if (dist[c] == 0xFF || len > max) {
        return 0;
    }
    for (int i = len - 1; i >= 0; i--) {
        cells[i] = (uint8_t)c;
        c = from[c];
    }
    return len;
}

void w_maze_start(w_maze_t *m)
{
    m->x = ONE / 2;
    m->y = ONE / 2;
    m->vx = 0;
    m->vy = 0;
    m->fell = 0;
    m->won = 0;
    m->hit = 0;
}

void w_maze_init(w_maze_t *m, int level, uint32_t seed)
{
    memset(m, 0, sizeof *m);
    if (level < 1) {
        level = 1;
    }
    m->rng = seed ? seed : 1;
    const int n = w_maze_cells(level);
    m->n = (uint8_t)n;
    memset(m->wall, 3, sizeof m->wall);

    /* Carve: walk to a cell not yet visited, back up when there is none. */
    uint8_t seen[N_MAX * N_MAX] = { 0 };
    uint8_t stack[N_MAX * N_MAX];
    int depth = 0;
    stack[depth++] = 0;
    seen[0] = 1;
    while (depth > 0) {
        const int c = stack[depth - 1];
        const int x = c % n, y = c / n;
        int dirs[4], n_dirs = 0;
        for (int d = 0; d < 4; d++) {
            const int tx = x + DX[d], ty = y + DY[d];
            if (tx >= 0 && tx < n && ty >= 0 && ty < n && !seen[ty * n + tx]) {
                dirs[n_dirs++] = d;
            }
        }
        if (n_dirs == 0) {
            depth--;
            continue;
        }
        const int d = dirs[pick(m, n_dirs)];
        knock(m, x, y, d);
        const int to = (y + DY[d]) * n + x + DX[d];
        seen[to] = 1;
        stack[depth++] = (uint8_t)to;
    }
    /* A few more openings, so there is more than one way round. */
    for (int i = 0; i < n - 3; i++) {
        const int x = pick(m, n - 1), y = pick(m, n - 1);
        knock(m, x, y, pick(m, 2) ? W_DIR_RIGHT : W_DIR_DOWN);
    }

    /* The goal is the cell furthest from the start. */
    uint8_t dist[N_MAX * N_MAX], from[N_MAX * N_MAX];
    distances(m, dist, from);
    int goal = n * n - 1;
    for (int c = 0; c < n * n; c++) {
        if (dist[c] != 0xFF && dist[c] > dist[goal]) {
            goal = c;
        }
    }
    m->goal_x = (uint8_t)(goal % n);
    m->goal_y = (uint8_t)(goal / n);

    /* Holes: some on the way (never two in a row, never near the start or
     * right at the goal), the rest off it, where a wrong turn finds them. */
    uint8_t on_path[N_MAX * N_MAX] = { 0 };
    for (int c = goal; c != 0; c = from[c]) {
        on_path[c] = 1;
    }
    on_path[0] = 1;
    uint8_t holed[N_MAX * N_MAX] = { 0 };
    int want_on = holes_on_path(level);
    const int want = w_maze_hole_count(level);
    for (int tries = 0; tries < 400 && m->n_holes < want; tries++) {
        const int c = pick(m, n * n);
        if (holed[c] || c == goal || dist[c] < 3) {
            continue;
        }
        if (on_path[c]) {
            if (want_on == 0 || dist[c] + 2 > dist[goal] || holed[from[c]]) {
                continue;
            }
            bool next_holed = false;
            for (int k = 0; k < n * n; k++) {
                next_holed = next_holed || (on_path[k] && holed[k] && from[k] == c);
            }
            if (next_holed) {
                continue;
            }
            want_on--;
        } else if (m->n_holes + want_on >= want) {
            continue; /* the places left are for the ones on the way */
        }
        holed[c] = 1;
        m->hole_x[m->n_holes] = (uint8_t)(c % n);
        m->hole_y[m->n_holes] = (uint8_t)(c / n);
        m->n_holes++;
    }
    w_maze_start(m);
}

static int32_t isqrt(int32_t v)
{
    int32_t r = 0, bit = 1 << 30;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

/* Pushes the ball out of one wall (a box) and takes the speed into it away. */
static void against(w_maze_t *m, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    const int32_t r = W_MAZE_BALL_R;
    const int32_t px = m->x < x1 ? x1 : m->x > x2 ? x2 : m->x;
    const int32_t py = m->y < y1 ? y1 : m->y > y2 ? y2 : m->y;
    int32_t dx = m->x - px, dy = m->y - py;
    const int32_t d2 = dx * dx + dy * dy;
    if (d2 >= r * r) {
        return;
    }
    int32_t d = isqrt(d2);
    if (d == 0) {
        /* The middle of the ball is inside the wall: out by the nearest face. */
        const int32_t left = m->x - x1, right = x2 - m->x, up = m->y - y1, down = y2 - m->y;
        int32_t least = left;
        dx = -1;
        dy = 0;
        if (right < least) {
            least = right;
            dx = 1;
            dy = 0;
        }
        if (up < least) {
            least = up;
            dx = 0;
            dy = -1;
        }
        if (down < least) {
            least = down;
            dx = 0;
            dy = 1;
        }
        m->x += dx * (least + r);
        m->y += dy * (least + r);
        d = 1;
    } else {
        const int32_t push = r - d + 1;
        m->x += dx * push / d;
        m->y += dy * push / d;
    }
    /* speed towards the wall: turned round and mostly lost */
    const int32_t vn = (m->vx * dx + m->vy * dy) / d;
    if (vn < 0) {
        if (-vn > HIT_SPEED) {
            m->hit = 1;
        }
        const int32_t take = vn * (100 + BOUNCE_PCT) / 100;
        m->vx -= take * dx / d;
        m->vy -= take * dy / d;
    }
}

static void walls(w_maze_t *m)
{
    const int n = m->n;
    const int32_t h = W_MAZE_WALL_H, r = W_MAZE_BALL_R;
    const int cx = (int)(m->x / ONE), cy = (int)(m->y / ONE);
    for (int y = cy - 1; y <= cy + 1; y++) {
        for (int x = cx - 1; x <= cx + 1; x++) {
            if (x < 0 || y < 0 || x >= n || y >= n) {
                continue;
            }
            const int32_t ox = x * ONE, oy = y * ONE;
            if (x + 1 < n && (m->wall[y][x] & 1)) {
                against(m, ox + ONE - h, oy - h, ox + ONE + h, oy + ONE + h);
            }
            if (y + 1 < n && (m->wall[y][x] & 2)) {
                against(m, ox - h, oy + ONE - h, ox + ONE + h, oy + ONE + h);
            }
        }
    }
    /* the frame round the board */
    const int32_t lo = h + r, hi = n * ONE - h - r;
    if (m->x < lo) {
        m->x = lo;
        m->hit = m->hit || -m->vx > HIT_SPEED;
        m->vx = m->vx < 0 ? -m->vx * BOUNCE_PCT / 100 : m->vx;
    } else if (m->x > hi) {
        m->x = hi;
        m->hit = m->hit || m->vx > HIT_SPEED;
        m->vx = m->vx > 0 ? -m->vx * BOUNCE_PCT / 100 : m->vx;
    }
    if (m->y < lo) {
        m->y = lo;
        m->hit = m->hit || -m->vy > HIT_SPEED;
        m->vy = m->vy < 0 ? -m->vy * BOUNCE_PCT / 100 : m->vy;
    } else if (m->y > hi) {
        m->y = hi;
        m->hit = m->hit || m->vy > HIT_SPEED;
        m->vy = m->vy > 0 ? -m->vy * BOUNCE_PCT / 100 : m->vy;
    }
}

static int32_t clampi(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int32_t tilt(int mg)
{
    if (mg > -DEAD_MG && mg < DEAD_MG) {
        return 0;
    }
    /* No jump at the edge of the dead zone: the least tilt gives the least push. */
    return clampi(mg > 0 ? mg - DEAD_MG : mg + DEAD_MG, -TILT_MAX_MG, TILT_MAX_MG);
}

void w_maze_step(w_maze_t *m, int ax_mg, int ay_mg, int dt_ms)
{
    m->hit = 0;
    if (m->fell || m->won || dt_ms <= 0) {
        return;
    }
    if (dt_ms > 60) {
        dt_ms = 60;
    }
    const int32_t tx = tilt(ax_mg), ty = tilt(ay_mg);
    m->vx += tx * ACCEL * ONE / 1000 * dt_ms / 1000;
    m->vy += ty * ACCEL * ONE / 1000 * dt_ms / 1000;
    m->vx -= m->vx * dt_ms * FRICTION / 10000;
    m->vy -= m->vy * dt_ms * FRICTION / 10000;
    /* Rolling resistance works against the motion and never reverses it. It
     * is shared between the two directions so a diagonal roll loses no more
     * than a straight one. */
    const int32_t ux = m->vx < 0 ? -m->vx : m->vx, uy = m->vy < 0 ? -m->vy : m->vy;
    const int32_t speed = ux > uy ? ux + uy / 2 : uy + ux / 2; /* near enough to the length */
    if (speed > 0) {
        const int32_t lose = ROLL * dt_ms / 1000;
        const int32_t lx = lose * ux / speed, ly = lose * uy / speed;
        m->vx = ux <= lx ? 0 : m->vx < 0 ? m->vx + lx : m->vx - lx;
        m->vy = uy <= ly ? 0 : m->vy < 0 ? m->vy + ly : m->vy - ly;
    }
    m->vx = clampi(m->vx, -SPEED_MAX, SPEED_MAX);
    m->vy = clampi(m->vy, -SPEED_MAX, SPEED_MAX);

    const int32_t mx = m->vx * dt_ms / 1000, my = m->vy * dt_ms / 1000;
    const int32_t far = (mx < 0 ? -mx : mx) > (my < 0 ? -my : my) ? (mx < 0 ? -mx : mx) : (my < 0 ? -my : my);
    const int32_t steps = far / SUBSTEP + 1;
    for (int32_t i = 0; i < steps && !m->fell && !m->won; i++) {
        /* spread the move evenly; the last step takes up the remainder */
        m->x += mx * (i + 1) / steps - mx * i / steps;
        m->y += my * (i + 1) / steps - my * i / steps;
        walls(m);
        walls(m); /* a corner: out of one wall may be into the next */
        for (int k = 0; k < m->n_holes; k++) {
            const int32_t dx = m->x - (m->hole_x[k] * ONE + ONE / 2), dy = m->y - (m->hole_y[k] * ONE + ONE / 2);
            if (dx * dx + dy * dy < W_MAZE_HOLE_CATCH * W_MAZE_HOLE_CATCH) {
                m->fell = (uint8_t)(k + 1);
                m->vx = 0;
                m->vy = 0;
            }
        }
        const int32_t gx = m->x - (m->goal_x * ONE + ONE / 2), gy = m->y - (m->goal_y * ONE + ONE / 2);
        /* The star's square, not its middle: a ball sliding along a wall
         * through it has arrived as surely as one rolled over the star. */
        if (!m->fell && gx > -W_MAZE_GOAL_CATCH && gx < W_MAZE_GOAL_CATCH && gy > -W_MAZE_GOAL_CATCH &&
            gy < W_MAZE_GOAL_CATCH) {
            m->won = 1;
            m->vx = 0;
            m->vy = 0;
        }
    }
}
