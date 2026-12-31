/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_inside.h"
#include "bird_vector.h"

enum { STRIP_H = CELL_H / STRIPS, LEFT = (SENSOR_W - CELLS_X * CELL_W) / 2, ABOVE = (SENSOR_H - CELLS_Y * CELL_H) / 2 };
#define CELL_WIDE (CELL_W * PX)
#define CELL_HIGH (CELL_H * PX)
#define FLAT (STRIP_H * PX)

#define SHARE(age) ((age) ? (age) > 1 ? OLD * OLD : OLD : 1)
#define NO_MORE 1e30
#define EACH_ROW 0x0001010101010101ul
#define PLACE 512
#define NO_CELL 4

static struct bird_map *past(struct bird_focus *f, int age) { return f->map + (f->k - 1 - age + POOLED) % POOLED; }

static double nine(double v) { return (double)(long)(v * 1e9 + .5) / 1e9; }
static int usable(int d) { return d < 1 << 30 && d > -(1 << 30); }
static int parted(const struct bird_near *q) { return q->part < 1; }
static int has_read(const struct bird_map *m, int i) { return m->at.rank[i] < 2 && usable(m->at.d[i]); }

static struct bird_box on_sensor(struct bird_box b) { return (struct bird_box){ b.x0 * SENSOR_W, b.y0 * SENSOR_H, b.x1 * SENSOR_W, b.y1 * SENSOR_H }; }

static double left(const struct bird_cells *at, int x) { return LEFT + at->first * CELL_W + x * at->step; }
static double above(const struct bird_cells *at, int y) { return ABOVE + (y * STRIPS + at->strip) * STRIP_H; }
static struct bird_point cell_at(const struct bird_map *m, int i) { return (struct bird_point){ left(&m->at, i % CELLS_X), above(&m->at, i / CELLS_X) }; }

static double part(double a, double n, double low, double high) { return max2(min2(a + n, high) - max2(a, low), 0) / min2(n, max2(high - low, 1)); }
static int touch(double a, double n, double low, double high) { return min2(a + n, high) > max2(a, low); }

static struct bird_box shrunk(struct bird_box b)
{
    const struct bird_point a = mid(b);
    const double w = (b.x1 - b.x0) / 2 * SHRINK, h = (b.y1 - b.y0) / 2 * SHRINK;

    return (struct bird_box){ a.x - w, a.y - h, a.x + w, a.y + h };
}

static double share_of(struct bird_point p, struct bird_box b) { return part(p.y, STRIP_H, b.y0, b.y1) * part(p.x, CELL_W, b.x0, b.x1); }
static double covered(const struct bird_map *m, struct bird_point p) { return max2(share_of(p, m->inner), m->small * share_of(p, m->aim)); }

static int cell(double v, int n) { return (int)clip(v, 0, n - 1); }

static struct bird_span span(const struct bird_cells *at, struct bird_box b, double wide, double high)
{
    return (struct bird_span){ cell((b.x0 - wide - CELL_W - left(at, 0)) / at->step, CELLS_X), cell((b.y0 - high - STRIP_H - above(at, 0)) / CELL_H, CELLS_Y),
                               cell((b.x1 + wide - left(at, 0)) / at->step, CELLS_X), cell((b.y1 + high - above(at, 0)) / CELL_H, CELLS_Y) };
}

struct bird_span bird_near(const struct bird_cells *at, const struct bird_box *body, const struct bird_box *aim)
{
    const struct bird_box b = on_sensor(*body), a = on_sensor(*aim);

    return span(at, (struct bird_box){ min2(b.x0, a.x0), min2(b.y0, a.y0), max2(b.x1, a.x1), max2(b.y1, a.y1) }, RING * CELL_W + 1, RING * CELL_H + 1);
}

static void sort(struct bird_focus *f, struct bird_map *m)
{
    const int n = m->n;
    long *key = f->key;

    for (int i = 0; i < n; i++)
        key[i] = (long)(f->unsorted[i].d * 256) * PLACE + i;
    for (int gap = 701; gap; gap = gap > 1 ? imax(gap * 4 / 9, 1) : 0)
        for (int i = gap; i < n; i++) {
            const long x = key[i];
            int j = i;

            for (; j >= gap && key[j - gap] > x; j -= gap)
                key[j] = key[j - gap];
            key[j] = x;
        }
    for (int i = 0; i < n; i++)
        m->near[i] = f->unsorted[key[i] & (PLACE - 1)];
}

static double placed(double *v, int n, int k)
{
    for (int low = 0, high = n - 1; low < high;) {
        const double x = v[k];
        int i = low, j = high;

        while (i <= j) {
            for (; v[i] < x; i++)
                ;
            for (; v[j] > x; j--)
                ;
            if (i <= j) {
                const double y = v[i];

                v[i++] = v[j];
                v[j--] = y;
            }
        }
        if (j < k)
            low = i;
        if (i > k)
            high = j;
    }
    return v[k];
}

static double at_share(double *v, int n, double share)
{
    int k;
    const double t = between(share, n, &k), a = placed(v, n, k);
    double b = k + 1 < n ? v[k + 1] : a;

    for (int i = k + 2; i < n; i++)
        b = min2(b, v[i]);
    return mix(a, b, t);
}

static double bent(const struct bird_focus *f, double r) { return min2(f->bow * f->bow * r * r, f->steep * f->steep * r); }

struct depth { double d, all, errs; int lines; };

static int depths(const struct bird_line *l, double lean, struct depth *q)
{
    const float32x4x2_t v = vld2q_f32(&l->d);
    const uint32x4_t on = vcgtq_f32(v.val[1], vdupq_n_f32(0));
    const float32x4_t d = v.val[0], errs = v.val[1], none = vdupq_n_f32(1e30f);
    const float32x4_t some = vbslq_f32(on, errs, vdupq_n_f32(0));
    const double wide = (double)vmaxvq_f32(vbslq_f32(on, d, vnegq_f32(none))) - vminvq_f32(vbslq_f32(on, d, none));
    struct bird_line by[LINES];
    int n = 0, of = 0;

    if (wide <= lean + SIGMAS * vminvq_f32(vbslq_f32(on, errs, none))) {
        const float64x2_t low = vcvt_f64_f32(vget_low_f32(some)), high = vcvt_high_f64_f32(some);

        *q = (struct depth){ .errs = vaddvq_f64(vaddq_f64(vmulq_f64(low, low), vmulq_f64(high, high))), .lines = (int)vaddvq_u32(vshrq_n_u32(on, 31)) };
        return q->lines > 0;
    }
    for (int i = 0; i < LINES; i++)
        if (l[i].errs > 0) {
            int j = n++;

            for (; j && by[j - 1].d > l[i].d; j--)
                by[j] = by[j - 1];
            by[j] = l[i];
        }
    for (int i = 0; i < n; i++) {
        const double t = 1 / square(by[i].errs);

        if (!of || by[i].d - q[of - 1].d > lean + SIGMAS * root(1 / t + 1 / q[of - 1].all)) {
            q[of++] = (struct depth){ by[i].d, t, square(by[i].errs), 1 };
            continue;
        }
        q[of - 1].all += t;
        q[of - 1].d += t / q[of - 1].all * (by[i].d - q[of - 1].d);
        q[of - 1].errs += square(by[i].errs);
        q[of - 1].lines++;
    }
    return of;
}

static int surrounds(struct bird_focus *f)
{
    struct bird_map *m = f->last;
    const double lean = root(bent(f, FLAT * FLAT));
    int more = (m->span.x1 - m->span.x0 + 1) * (m->span.y1 - m->span.y0 + 1);
    const double whole = m->at.step / (double)CELL_W;
    struct { double in, aim; int ring, off, beside; } column[CELLS_X], *c;
    int bare = 1;

    m->n = 0;
    clear(m->errs, sizeof m->errs);
    for (int x = m->span.x0; x <= m->span.x1; x++) {
        const double at = left(&m->at, x);

        c = column + x;
        c->in = part(at, CELL_W, m->inner.x0, m->inner.x1);
        c->aim = part(at, CELL_W, m->aim.x0, m->aim.x1);
        c->ring = touch(at, CELL_W, m->b.x0 - RING * CELL_W, m->b.x1 + RING * CELL_W);
        c->off = !touch(at, CELL_W, m->b.x0, m->b.x1);
        c->beside = !touch(at, CELL_W, m->b.x0 - CELL_W / 2, m->b.x1 + CELL_W / 2);
    }
    for (int y = m->span.y0; y <= m->span.y1; y++) {
        const double at = above(&m->at, y), in = part(at, STRIP_H, m->inner.y0, m->inner.y1), aim = m->small * part(at, STRIP_H, m->aim.y0, m->aim.y1);
        const int off = !touch(at, STRIP_H, m->b.y0, m->b.y1), beside = !touch(at, STRIP_H, m->b.y0 - CELL_H / 2, m->b.y1 + CELL_H / 2), ring = touch(at, STRIP_H, m->b.y0 - RING * CELL_H, m->b.y1 + RING * CELL_H);

        for (int x = m->span.x0; x <= m->span.x1; x++) {
            const int i = y * CELLS_X + x;
            const double on = max2(in * column[x].in, aim * column[x].aim);

            struct bird_near q = { m->at.d[i] / 256., (float)(whole * on), 1, 0, (unsigned char)x, (unsigned char)y, off | column[x].off, beside | column[x].beside };
            struct depth part[LINES];
            int parts, lines = 0;

            bare &= !(on > 0);
            more--;
            if (!ring || !column[x].ring)
                continue;
            parts = m->at.rank[i] < NO_CELL ? depths(f->lines[i], lean, part) : 0;
            q.errs = m->errs[i] = (float)(parts == 1 ? part[0].errs / square(part[0].lines) : f->said);
            if (parts < 2 || m->n + parts + more > CELLS) {
                if (has_read(m, i))
                    f->unsorted[m->n++] = q;
                continue;
            }
            for (int k = 0; k < parts; k++)
                lines += part[k].lines;
            for (int k = 0; k < parts; k++) {
                q.d = part[k].d;
                q.part = (float)part[k].lines / (float)lines;
                q.errs = (float)(part[k].errs / square(part[k].lines));
                f->unsorted[m->n++] = q;
            }
        }
    }
    return bare;
}

static void scatter(struct bird_focus *f)
{
    const struct bird_map *now = f->last;
    int n = 0;

    for (int k = 0; k < now->n; k++)
        if (now->near[k].in > 0 && !parted(now->near + k))
            f->pair[n++] = now->near[k].errs;
    if (n) {
        f->known = imin(f->known + n, RECENT);
        f->said += n / (double)f->known * (at_share(f->pair, n, .5) - f->said);
    }
    f->noise = clip(root(f->said), NOISE_LEAST, NOISE_MOST);
}

static double counts(const struct bird_focus *f, const struct bird_near *q) { return f->said / q->errs; }

static int allowed(const struct bird_focus *f, double d) { return d >= f->can.near && d <= f->can.far; }

static struct bird_cell *moved_on(struct bird_focus *f, int age, struct bird_cell *to)
{
    const struct bird_map *m = past(f, age);
    const struct bird_reach can = f->can, bare = f->bare;
    const double move = m->move, in = SHARE(age), out = m->at.step / (double)CELL_W * SHARE(age);
    int barred = 0;

    for (const struct bird_near *q = m->near, *end = q + m->n; q < end; q++) {
        const double d = q->d + move, seen = q->in * in;
        const int fits = d >= can.near && d <= can.far;

        barred |= !fits && q->in > 0;
        if (!fits || (d > bare.near && d < bare.far) || (!(q->in > 0) && !q->out))
            continue;
        *to++ = (struct bird_cell){ d, seen * (age ? 1 : q->part), q->out * out * q->part, seen };
    }
    f->barred |= barred && !age;
    *to++ = (struct bird_cell){ .d = NO_MORE };
    return to;
}

static int pool(struct bird_focus *f)
{
    static const struct bird_cell none = { .d = NO_MORE };
    const struct bird_cell *run[POOLED];
    struct bird_cell *c = f->pool, *end = f->cell;
    double in = 0, out = 0, seen = 0;

    f->barred = 0;
    for (int age = 0; age < POOLED; age++) {
        run[age] = age < f->maps ? end : &none;
        end = age < f->maps ? moved_on(f, age, end) : end;
    }
    for (;; c++) {
        int next = 0;

#pragma clang loop unroll(full)
        for (int r = 1; r < POOLED; r++)
            next = run[r]->d < run[next]->d ? r : next;
        *c = (struct bird_cell){ run[next]->d, in, out, seen };
        if (run[next]->d >= NO_MORE)
            return (int)(c - f->pool);
        in += run[next]->in;
        out += run[next]->out;
        seen += run[next]->per;
        run[next]++;
    }
}

static int layer_of_bird(struct bird_focus *f, double tol, double *best)
{
    const struct bird_cell *c = f->pool;
    const int n = pool(f);
    const double all = c[n].in, around = c[n].out, least = .15 * OLD * OLD * f->last->at.step / CELL_W;
    double top = 0, way = 0;
    int layers = 0, found = 0;

    for (int i = 0, a = 0, b = 0; i < n; i++) {
        for (; c[i].d - c[a].d > tol; a++)
            way -= (c[a + 1].in - c[a].in) * c[a].d;
        for (; b < n && c[b].d - c[i].d <= tol; b++)
            way += (c[b + 1].in - c[b].in) * c[b].d;
        if (c[i + 1].in - c[i].in > least) {
            const double in = nine(c[b].in - c[a].in);

            if (nine(c[b].per - c[a].per) >= GROUP_LEAST && in / all >= GROUP_SHARE)
                f->cell[layers++] = (struct bird_cell){ way / (c[b].in - c[a].in), in, nine(c[b].out - c[a].out), 0 };
        }
    }
    while (layers) {
        struct bird_cell l = f->cell[0];
        double s, v;
        int left = 0;

        for (int i = 1; i < layers; i++) {
            const struct bird_cell *x = f->cell + i;

            if (x->in > l.in || (x->in == l.in && (x->out > l.out || (x->out == l.out && x->d > l.d))))
                l = *x;
        }
        s = l.in / all;
        if (found && s * ln((s + SOFT) / SOFT) <= top)
            break;
        v = s * ln((s + SOFT) / ((around > 0 ? l.out / around : 0) + SOFT));
        if (!found || v > top) {
            found = 1;
            top = v;
            *best = l.d;
        }
        for (int i = 0; i < layers; i++)
            if (mag(f->cell[i].d - l.d) > tol)
                f->cell[left++] = f->cell[i];
        layers = left;
    }
    return found;
}

static void leans(struct bird_focus *f)
{
    const double most = (f->of ? f->size : CELL_WIDE) / SHORTEST;

    f->steep = max2(f->large > 0 && (!f->of || f->large < most) ? f->large : most, 1e-6);
    f->bow = f->steep / (2 * ROUND * max2(f->size, 1));
}

static double seen_at(const struct bird_focus *f, double speed) { return speed * f->steep * f->steep; }

double bird_walks(const struct bird_focus *f, double h) { return seen_at(f, WALKS) * h; }

static double aside(struct bird_point p, struct bird_point from, double *u, double *v)
{
    *u = (p.x + CELL_W / 2 - from.x) * PX;
    *v = (p.y + STRIP_H / 2 - from.y) * PX;
    return *u * *u + *v * *v;
}

static struct bird_point corner(const struct bird_map *m, int p) { return (struct bird_point){ left(&m->at, p % CELLS_X), ABOVE + p / CELLS_X * STRIP_H }; }

static int spread_from(struct bird_focus *f, int start, int at)
{
    const struct bird_cell *c = f->cell;
    const double same = KEEP * KEEP * f->noise * f->noise;
    const int wide = CELL_W / f->last->at.step;
    unsigned int *open = f->open + STRIPS;
    int n = at + 1;

    f->line[at] = (short)start;
    open[start / CELLS_X] &= ~(1u << start % CELLS_X);
    for (int k = at; k < n; k++) {
        const int i = f->line[k], x = i % CELLS_X, y = i / CELLS_X, first = imax(x - wide, 0);
        const uint32x4_t within = vdupq_n_u32((uint32_t)((2ul << (x + wide)) - (1ul << first)));
        const uint32x4_t above = u32x4(open + y - STRIPS) & within, below = u32x4(open + y + 1) & within;
        const uint16x8_t any = vcombine_u16(vqmovn_u32(above), vqmovn_u32(below));
        unsigned int rows[2 * STRIPS + 2];

        u32x4_to(rows, above);
        u32x4_to(rows + STRIPS + 1, below);
        for (unsigned long hit = vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vtstq_u16(any, any))), 0) & EACH_ROW; hit; hit &= hit - 1) {
            const int of = __builtin_ctzl(hit) / 8, t = y - STRIPS + of;
            const struct bird_cell *row = c + t * CELLS_X;
            const double *bend = f->bend[__builtin_abs(t - y)];

            for (unsigned int near = rows[of]; near; near &= near - 1) {
                const int s = __builtin_ctz(near);
                const double apart = mag(c[i].d - row[s].d) - bend[__builtin_abs(s - x)];

                if (apart > 0 && apart * apart > same * (min2(c[i].per, 1 / SHARE(2)) + min2(row[s].per, 1 / SHARE(2))))
                    continue;
                open[t] &= ~(1u << s);
                f->line[n++] = (short)(t * CELLS_X + s);
            }
        }
    }
    return n;
}

static void gathers(struct bird_focus *f, double about)
{
    const struct bird_map *now = f->last;
    const double deep = f->steep * f->size, wide = KEEP * f->noise, same = KEEP * KEEP * f->noise * f->noise, said = f->said;
    struct bird_cell *c = f->cell;
    unsigned int *open = f->open + STRIPS;

    clear(f->open, sizeof f->open);
    clear(f->bird, sizeof f->bird);
    for (int age = 0; age < f->maps; age++) {
        const struct bird_map *m = past(f, age);
        const double move = m->move;
        int column[CELLS_X];

        for (int x = 0; x < CELLS_X; x++) {
            const int at = (m->at.first - now->at.first) * CELL_W + x * m->at.step;

            column[x] = at >= 0 && at % now->at.step == 0 && at / now->at.step < CELLS_X ? at / now->at.step : -1;
        }
        for (const struct bird_near *q = m->near, *end = q + m->n; q < end; q++) {
            const int x = column[q->x], y = q->y * STRIPS + m->at.strip, p = y * CELLS_X + x;
            const double sure = said / q->errs, t = SHARE(age) * sure;
            double e;

            if (x < 0)
                continue;
            if (!(open[y] >> x & 1)) {
                open[y] |= 1u << x;
                c[p] = (struct bird_cell){ q->d + move, t, q->beside * t, 0 };
                continue;
            }
            e = q->d + move - c[p].d;
            if (e * e > same * (1 / sure + 1 / c[p].in))
                continue;
            c[p].in += t;
            c[p].d += t / c[p].in * e;
            c[p].out += q->beside * t;
        }
    }
    for (int y = 0; y < ROWS; y++)
        for (unsigned int row = open[y]; row; row &= row - 1) {
            const int x = __builtin_ctz(row);
            struct bird_cell *q = c + y * CELLS_X + x;
            const double u = q->d - about, v = wide * root(q->per = 1 / q->in);

            if (u < -NECK_NEAR * deep - v || u > NECK_FAR * deep + v)
                open[y] &= ~(1u << x);
        }
    for (int i = 0; i <= STRIPS; i++)
        for (int k = 0; k < 3; k++)
            f->bend[i][k] = root(bent(f, square(k * now->at.step * PX) + square(i * FLAT)));
}

static void settles(struct bird_focus *f, int known, double about)
{
    struct bird_map *m = f->last;
    short *nearest_of = f->line;
    int n = 0;

    for (int i = 0; i < m->n; i++)
        if (parted(m->near + i))
            nearest_of[m->near[i].y * CELLS_X + m->near[i].x] = -1;
    for (int i = 0; i < m->n && known; i++)
        if (parted(m->near + i)) {
            short *at = nearest_of + m->near[i].y * CELLS_X + m->near[i].x;

            *at = *at < 0 || mag(m->near[i].d - about) < mag(m->near[*at].d - about) ? (short)i : *at;
        }
    for (int i = 0; i < m->n; i++) {
        const struct bird_near *q = m->near + i;
        const int at = q->y * CELLS_X + q->x;

        if (parted(q)) {
            if (nearest_of[at] != i)
                continue;
            m->at.d[at] = (int)(q->d * 256);
            m->at.rank[at] = 1;
            m->errs[at] = q->errs;
        }
        m->near[n++] = *q;
    }
    m->n = n;
}

static void pieces(struct bird_focus *f, double about, double wide)
{
    const struct bird_map *now = f->last;
    const struct bird_point to = mid(now->aim);
    const struct bird_cell *c = f->cell;
    const double ball = ROUND * f->size, same = KEEP * KEEP * f->noise * f->noise;
    double body = 1e30, part = 1e30, head, u, v;
    struct { int at, end; } layers = { 0, 0 }, of_part = { 0, 0 };
    const unsigned int *open = f->open + STRIPS;
    int most = 0, end = 0, strips = 0;

    gathers(f, about);
    for (int age = 0; age < f->maps; age++)
        strips |= 1 << past(f, age)->at.strip;
    head = 1.57 * ball * ball / (CELL_WIDE * CELL_HIGH * now->at.step / CELL_W) * __builtin_popcount((unsigned)strips);
    for (int y = 0; y < ROWS; y++)
        while (open[y]) {
            const int p = y * CELLS_X + __builtin_ctz(open[y]), from = end;
            double next = 1e30, beyond = 0, w = 0, e;
            int in = 0, layer = 0, first = p;

            end = spread_from(f, p, from);
            for (int k = from; k < end; k++) {
                const int o = f->line[k];
                double r;

                if (c[o].out >= c[o].in) {
                    beyond += c[o].in * c[o].d;
                    w += c[o].in;
                    continue;
                }
                r = aside(corner(now, o), to, &u, &v);
                in++;
                layer += mag(c[o].d - about) <= wide;
                if (r < next && covered(now, corner(now, o)) > 0) {
                    next = r;
                    first = o;
                }
            }
            e = w > 0 ? beyond / w - c[first].d : 1e30;
            if (layer > most) {
                most = layer;
                body = next;
                layers.at = from;
                layers.end = end;
            }
            if (next < part && (in >= head || c[first].d >= about - wide) && e * e > same * (c[first].per + 1 / max2(w, 1e-9))) {
                part = next;
                of_part.at = from;
                of_part.end = end;
            }
        }
    if (part < body)
        layers = of_part;
    for (int k = layers.at; k < layers.end; k++)
        f->bird[f->line[k] / CELLS_X] |= 1u << f->line[k] % CELLS_X;
}

static double on_piece(const struct bird_focus *f, const struct bird_near *q) { return f->bird[q->y * STRIPS + f->last->at.strip] >> q->x & 1 ? q->in * CELL_W / f->last->at.step : 0; }

static double surface(struct bird_focus *f, double *at, double *blind)
{
    const struct bird_map *m = f->last;
    const struct bird_point to = mid(m->aim);
    const double ball = ROUND * f->size * (f->by == BIRD_BODY ? 3 : 1), bow = f->steep / (2 * ball);
    const double lean = 4 / (f->steep * f->steep), first[3] = { lean, lean, 1 / (ROUNDER * bow * ROUNDER * bow) };
    const double share = clip(f->apart, 8, SHAPE) / SHAPE;
    double sum[4] = { 0 }, all = 0, err = 0, open = 0, half, a[3][5];
    struct { double x, y, r, e, n, t; } *q = (void *)f->cell;
    int cells = 0, middle = 0;

    for (int i = 0; i < m->n; i++)
        cells += on_piece(f, m->near + i) > 0;
    if (!cells)
        return 0;
    for (int i = 0; i < m->n; i++) {
        const double on = on_piece(f, m->near + i);

        q[i].t = 0;
        if (!(on > 0))
            continue;
        q[i].r = root(aside(cell_at(m, m->near[i].y * CELLS_X + m->near[i].x), to, &q[i].x, &q[i].y) + (CELL_WIDE * CELL_WIDE + FLAT * FLAT) / 12);
        q[i].e = f->steep / 2 * max2(q[i].r - ball, 0);
        q[i].n = f->noise * f->noise / (on * m->near[i].in * counts(f, m->near + i));
        q[i].t = 1 / (q[i].n + cells * q[i].e * q[i].e / share);
        all += q[i].t;
    }
    for (half = q[0].t; half < all / 2; half += q[middle].t)
        middle++;
    all = 0;
    for (int i = 0; i < m->n; i++) {
        const double r = min2(q[i].r, ball), near = r / q[i].r, n = q[i].n, t = q[i].t, e = q[i].e;
        const double off = mag(m->near[i].d - m->near[middle].d) - root(bent(f, q[i].r * q[i].r));
        const double x[4] = { q[i].x * near, q[i].y * near, r * r, m->near[i].d - bow * r * r };

        if (!(t > 0) || (off > 0 && off * off > KEEP * KEEP * (n + q[middle].n)))
            continue;
        all += t;
        err += t * t * n;
        open += t * e;
        for (int j = 0; j < 4; j++) {
            sum[j] += t * x[j];
            for (int k = 0; k < 3; k++)
                f->shape[k][j] += t * x[k] * x[j];
        }
    }
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 4; j++)
            a[k][j] = f->shape[k][j] -= sum[k] * sum[j] / all;
        a[k][k] += first[k];
        a[k][4] = sum[k] / all;
    }
    for (int k = 0; k < 3; k++)
        for (int j = 0; j < 3; j++)
            for (int l = 4; j != k && l >= k; l--)
                a[j][l] -= a[j][k] / a[k][k] * a[k][l];
    *at = sum[3] / all;
    *blind = open * open / (all * all);
    for (int k = 0; k < 3; k++) {
        *at -= a[k][3] / a[k][k] * sum[k] / all;
        *blind += a[k][4] / a[k][k] * sum[k] / all;
        for (int j = 0; j < 4; j++)
            f->shape[k][j] *= 1 - share;
    }
    return err / (all * all);
}

struct bird_cells *bird_next(struct bird_focus *f) { return &f->map[f->k % POOLED].at; }

static void unsaid(struct bird_focus *f) { f->heard = f->triples[0] = f->triples[1] = 0; }

static void hears(struct bird_focus *f, int source)
{
    if (f->source != source)
        unsaid(f);
    f->source = source;
}

static void opens(struct bird_focus *f, double more)
{
    for (int j = 0; j < BIRD_WAYS; j++)
        f->way[j].xx += more;
    f->is.xx += more;
}

static int take(struct bird_focus *f, double ms, int of, int by, const struct bird_box *b, const struct bird_box *aim)
{
    struct bird_map *now = f->last = f->map + f->k++ % POOLED;
    const struct bird_point at = mid(*aim);
    const double way = hyp((f->aim.x - at.x) * SENSOR_W, (f->aim.y - at.y) * SENSOR_H) * PX;
    double head;
    int bare;

    f->apart = ms - f->seen;
    f->seen = ms;
    now->b = on_sensor(*b);
    now->aim = on_sensor(*aim);
    now->inner = shrunk(now->b);
    now->span = bird_near(&now->at, b, aim);
    now->move = 0;
    head = max2(now->b.x1 - now->b.x0, now->b.y1 - now->b.y0);
    now->small = min2(max2(now->aim.x1 - now->aim.x0, 2 * ROUND * head) / CELL_W, 1) * min2(max2(now->aim.y1 - now->aim.y0, 2 * ROUND * head) / STRIP_H, 1);
    f->aim = at;
    f->size = head * PX;
    f->maps = of == f->of ? imin(f->maps + 1, POOLED) : 1;
    f->of = of;
    leans(f);
    bare = surrounds(f);
    sort(f, now);
    scatter(f);
    if (f->maps == 1 || by != f->by) {
        clear(f->shape, sizeof f->shape);
        opens(f, f->maps > 1 ? bent(f, way * way) : 0);
    }
    f->by = by;
    for (int age = 1; age < f->maps; age++)
        past(f, age)->move += f->started ? f->apart / 1000 * f->is.v : 0;
    hears(f, of);
    return bare;
}

static double shaken(double errs) { return root(errs + TREMOR * TREMOR); }

struct bird_read bird_read(struct bird_focus *f, double ms, int of, int by, const struct bird_box *b, const struct bird_box *aim, int v)
{
    const int bare = take(f, ms, of, by, b, aim);
    const double wide = max2(NARROW * f->noise, root(bent(f, CELL_HIGH * CELL_HIGH)));
    struct bird_read r = { .d = BIRD_INVALID, .passed = bare, .spread = shaken(f->noise * f->noise) };
    double about = 0, at, err = 0;
    int found;

    found = !bare && layer_of_bird(f, wide, &about);
    settles(f, found, about);
    if (bare)
        return r;
    if (found) {
        pieces(f, about, wide);
        err = surface(f, &at, &r.blind);
    }
    r.passed = f->barred && !(err > 0);
    r.d = err > 0 ? (int)(at * 256) : f->started || (v != BIRD_INVALID && !allowed(f, v / 256.)) ? BIRD_INVALID : v;
    r.spread = err > 0 ? shaken(err) : r.spread;
    return r;
}

struct bird_read bird_read_point(struct bird_focus *f, double ms, struct bird_point at, int v, int rough)
{
    const double w = CELL_W / 2. / SENSOR_W, h = STRIP_H / 2. / SENSOR_H;
    const struct bird_box b = { at.x - w, at.y - h, at.x + w, at.y + h };
    double right, down;
    const struct bird_map *now;
    int i, beside;

    (void)take(f, ms, 0, BIRD_BODY, &b, &b);
    settles(f, f->started, f->is.x + f->is.v * (ms - f->t) / 1000);
    now = f->last;
    i = cell((now->b.y0 - above(&now->at, 0)) / CELL_H + .5, CELLS_Y) * CELLS_X + cell((now->b.x0 - left(&now->at, 0)) / now->at.step + .5, CELLS_X);
    (void)aside(cell_at(now, i), mid(now->aim), &right, &down);
    beside = mag(right) > CELL_WIDE / 2 || mag(down) > FLAT / 2;
    if (!has_read(now, i))
        return (struct bird_read){ beside ? BIRD_INVALID : v, rough, beside ? BIRD_BLANK_BESIDE : 0, shaken(f->noise * f->noise), 0, 0 };
    return (struct bird_read){ beside ? BIRD_INVALID : now->at.d[i], now->at.rank[i], beside ? BIRD_BESIDE : 0, shaken(f->noise * f->noise * now->errs[i] / f->said), 0, 0 };
}

static int backed(const struct bird_map *m, int i, double most)
{
    const int x = i % CELLS_X, next[4] = { x ? i - 1 : -1, x < CELLS_X - 1 ? i + 1 : -1, i - CELLS_X, i + CELLS_X };

    for (int k = 0; k < 4; k++)
        if (next[k] >= 0 && next[k] < CELLS && has_read(m, next[k]) && mag((m->at.d[i] - m->at.d[next[k]]) / 256.) <= most)
            return 1;
    return 0;
}

struct bird_read bird_read_area(struct bird_focus *f, double ms, struct bird_point at, struct bird_point cells)
{
    struct bird_read r = bird_read_point(f, ms, at, BIRD_INVALID, 0);
    const struct bird_map *now = f->last;
    const int own = r.d != BIRD_INVALID;
    const double about = f->is.x + f->is.v * (ms - f->t) / 1000, gate = SIGMAS * root(f->is.xx + r.spread * r.spread), off = (own ? r.d / 256. : f->other.x) - about;
    const int holds = ms - f->centred < f->as.wait && (f->as.sure || off > 0);
    const int gap = f->gaps > 0, asks = f->started && (holds || !(own || (f->doubts && (gap || r.passed))));
    double sum = 0, all = 0, near = 1e30, right, down;
    int first = -1;

    r.centre = own;
    if (own)
        f->gaps = f->started && mag(off) > gate ? GAPS : 0;
    else if (gap && !r.passed)
        f->gaps--;
    if (own && f->started && mag(off) <= GATE / SIGMAS * gate)
        return r;
    for (int i = 0; i < CELLS; i++) {
        const double far = aside(cell_at(now, i), mid(now->aim), &right, &down), x = now->at.d[i] / 256.;

        if (!has_read(now, i) || mag(right) > cells.x / 2 * CELL_WIDE || mag(down) > cells.y / 2 * CELL_HIGH)
            continue;
        if (asks && mag(x - about) <= gate) {
            const double t = CELL_WIDE * CELL_WIDE / (CELL_WIDE * CELL_WIDE + far);

            sum += t * x;
            all += t;
        }
        if (far < near && backed(now, i, KEEP * 1.4142135623730951 * f->noise)) {
            near = far;
            first = i;
        }
    }
    if (all > 0)
        return (struct bird_read){ .d = (int)(sum / all * 256), .rough = 1, .centre = !own && !r.passed && f->centred > 0 && !gap, .spread = r.spread, .blind = r.blind };
    if (!own && first >= 0 && !r.passed && !(gap && f->doubts))
        r.d = now->at.d[first];
    r.rough |= !own;
    return r;
}

struct bird_read bird_read_none(const struct bird_focus *f) { return (struct bird_read){ .d = BIRD_INVALID, .spread = f->read.spread }; }

struct bird_read bird_read_stock(struct bird_focus *f, int v, int rough)
{
    hears(f, BIRD_INVALID);
    f->of = 0;
    return (struct bird_read){ v, rough, 0, f->triples[rough] ? TREMOR : f->noise, 0, 0 };
}

static void scatters(struct bird_focus *f, double ms, double d)
{
    struct bird_told *was = f->told, *mid_one = f->told + 1;
    const int is = f->read.rough;
    const double said = square(f->read.spread) * (is && !f->triples[1] ? LESS * LESS : 1), u = (mid_one->ms - was->ms) / max2(ms - was->ms, 1);

    if (!f->triples[is]) {
        f->rough[is] = said;
        f->triples[is] = NOISE_TRUST;
    }
    if (f->heard > 1 && seen_at(f, FALLS) * square((ms - was->ms) / 1000) / 8 <= f->read.spread) {
        const int of = mid_one->rough;
        const double old = f->rough[of], off = square(mid_one->d - mix(was->d, d, u));
        const double e = of == was->rough && of == is ? off / (1 + u * u + (1 - u) * (1 - u)) : off - u * u * f->rough[is] - (1 - u) * (1 - u) * f->rough[was->rough];

        f->triples[of] = imin(f->triples[of] + 1, TRIPLES);
        f->rough[of] = max2(old + (min2(e, square(SIGMAS) * max2(old, said)) - old) / f->triples[of], 0);
    }
    *was = *mid_one;
    *mid_one = (struct bird_told){ d, ms, is };
    f->heard = imin(f->heard + 1, 2);
    f->read.spread = root(max2(square(f->read.spread), f->rough[is]));
}

double bird_errs(const struct bird_focus *f, const struct bird_read *r) { return max2(r->spread, f->triples[r->rough] > NOISE_TRUST ? root(f->rough[r->rough]) : 0); }

void bird_follow_start(struct bird_focus *f)
{
    f->started = f->doubts = f->side = f->heard = 0;
    f->young = YOUNG;
}

void bird_follow_again(struct bird_focus *f)
{
    unsaid(f);
    f->maps = f->doubts = f->young = 0;
    f->off = 0;
}

static struct bird_way way_from(const struct bird_focus *f, double d, double n)
{
    const double fast = seen_at(f, FLIGHT);

    return (struct bird_way){ d, 0, n, 0, fast * fast };
}

static void reads(struct bird_way *w, double d, double n)
{
    const double e = d - w->x, s = w->xx + n, x = w->xx / s, v = w->xv / s;

    w->x += x * e;
    w->v += v * e;
    w->vv -= v * w->xv;
    w->xv -= v * w->xx;
    w->xx -= x * w->xx;
}

static struct bird_way blend(const struct bird_way *w, const double *share)
{
    struct bird_way a = { 0 };

    for (int j = 0; j < BIRD_WAYS; j++) {
        a.x += share[j] * w[j].x;
        a.v += share[j] * w[j].v;
    }
    for (int j = 0; j < BIRD_WAYS; j++) {
        const double x = w[j].x - a.x, v = w[j].v - a.v;

        a.xx += share[j] * (w[j].xx + x * x);
        a.xv += share[j] * (w[j].xv + x * v);
        a.vv += share[j] * (w[j].vv + v * v);
    }
    return a;
}

double bird_bends(const struct bird_focus *f, double v, double h) { return f->extends > 0 ? 1 / (1 + clip(v * h / f->extends, -.5, .5)) : 1; }

static void goes(const struct bird_focus *f, struct bird_way *w, double h, double swing)
{
    const double a = square(seen_at(f, swing)), bends = bird_bends(f, w->v, h);

    w->x += h * w->v * bends;
    w->v *= bends * bends;
    w->xx += 2 * h * w->xv + h * h * w->vv + h * h * h / 3 * a;
    w->xv += h * w->vv + h * h / 2 * a;
    w->vv += h * a;
}

static struct bird_way all_go(const struct bird_focus *f, struct bird_way *w, const double *likely, double h)
{
    const double swing[BIRD_WAYS] = { CALM, f->as.swing, TURNS };

    for (int j = 0; j < BIRD_WAYS; j++)
        goes(f, w + j, h, swing[j]);
    return blend(w, likely);
}

static struct bird_way calms(const struct bird_focus *f, struct bird_way w)
{
    w.v = w.xv = 0;
    w.vv = square(seen_at(f, WALKS));
    return w;
}

static void meets(struct bird_focus *f, double ms)
{
    f->met = ms;
    f->held = f->is.xx;
}

static double odds(double v, double vv) { return ex(-min2(v * v / vv, 100) / 2) / root(vv); }

static int moves_itself(const struct bird_way *w) { return mag(w->v) > SIGMAS * root(w->vv); }

static void starts(struct bird_focus *f, struct bird_way w)
{
    const double calm = odds(w.v, w.vv + square(seen_at(f, WALKS))), flies = odds(w.v, w.vv + square(seen_at(f, FLIGHT)));

    for (int j = 0; j < BIRD_WAYS; j++) {
        f->way[j] = j ? w : calms(f, w);
        f->likely[j] = (j ? flies : calm) / (calm + (BIRD_WAYS - 1) * flies);
    }
    f->is = blend(f->way, f->likely);
    f->flies = moves_itself(&f->is);
    f->centred = f->gaps = 0;
}

void bird_follow_from(struct bird_focus *f, double ms, double at, double errs)
{
    starts(f, way_from(f, at, square(errs)));
    meets(f, ms);
    f->held = square(ANYWHERE);
    f->flew = -ANYWHERE;
    f->t = ms;
    f->started = 1;
    f->doubts = f->side = 0;
    f->off = 0;
}

void bird_follow_zooms(struct bird_focus *f, double by, double errs)
{
    struct bird_way *way[BIRD_WAYS + 1] = { &f->other };

    for (int j = 0; j < BIRD_WAYS; j++)
        way[j + 1] = f->way + j;
    for (int j = 0; j <= BIRD_WAYS; j++) {
        struct bird_way *w = way[j];

        *w = (struct bird_way){ by * w->x, by * w->v, square(by * root(w->xx) + errs), by * by * w->xv, by * by * w->vv };
    }
    f->is = blend(f->way, f->likely);
    f->told[0].d *= by;
    f->told[1].d *= by;
    f->from *= by;
    f->gate *= by;
    f->held = square(by * root(f->held) + errs);
    f->off *= by;
    f->maps = 0;
}

static void forecast(struct bird_focus *f, double h)
{
    struct bird_way next[BIRD_WAYS];
    double leaves[BIRD_WAYS], likely[BIRD_WAYS];

    for (int i = 0; i < BIRD_WAYS; i++)
        leaves[i] = f->more > 0 && i == BIRD_SITS ? (BIRD_WAYS - 1.) / BIRD_WAYS : 1 - ex(-1000 * h / KEEPS_MS[f->as.fast][i]);
    for (int j = 0; j < BIRD_WAYS; j++) {
        struct bird_way from[BIRD_WAYS];
        double share[BIRD_WAYS];

        likely[j] = 0;
        for (int i = 0; i < BIRD_WAYS; i++) {
            share[i] = f->likely[i] * (i == j ? 1 - leaves[i] : leaves[i] / (BIRD_WAYS - 1));
            likely[j] += share[i];
        }
        for (int i = 0; i < BIRD_WAYS; i++)
            share[i] /= likely[j];
        for (int i = 0; i < BIRD_WAYS; i++)
            from[i] = i && !j ? calms(f, f->way[i]) : f->way[i];
        from[BIRD_SITS].vv += j ? square(seen_at(f, f->more)) : 0;
        next[j] = blend(from, share);
    }
    f->more = 0;
    f->is = all_go(f, next, likely, h);
    for (int j = 0; j < BIRD_WAYS; j++) {
        f->way[j] = next[j];
        f->likely[j] = likely[j];
    }
}

static void strays_by(struct bird_focus *f, double share)
{
    f->weighed = min2(f->weighed + 1, RECENT);
    f->strays += (share - f->strays) / f->weighed;
}

static void weighs(struct bird_focus *f, double d, double n)
{
    double all = 0, wild = 0;

    for (int j = 0; j < BIRD_WAYS; j++) {
        struct bird_way *w = f->way + j;
        const double near = (1 - f->strays) * odds(d - w->x, w->xx + n), stray = f->strays * odds(d - w->x, w->xx + WILD * WILD * n);

        wild += f->likely[j] * stray;
        f->likely[j] *= near + stray;
        all += f->likely[j];
        reads(w, d, n * (near + WILD * WILD * stray) / (near + stray));
    }
    for (int j = 0; j < BIRD_WAYS; j++)
        f->likely[j] /= all;
    for (int i = 0; i < f->doubts; i++)
        strays_by(f, 1);
    strays_by(f, wild / all);
    f->is = blend(f->way, f->likely);
    f->flies = moves_itself(&f->is);
}

void bird_follow_as(struct bird_focus *f, const struct bird_manner *as)
{
    f->more = f->as.across > 0 ? 0 : as->across;
    f->as = *as;
}

static void sets_pace(struct bird_focus *f, double h)
{
    const double slips = 6 * f->read.spread * root(h) / max2(seen_at(f, FALLS), 1e-3);

    f->pace = h > 0 ? 1 - ex(-h / ex(.4 * ln(max2(slips, 1e-9)))) : 1;
}

static double chance(const struct bird_focus *f) { return 2 * f->pace / (2 - f->pace) * (f->is.xx + square(f->read.spread)); }

static double late(const struct bird_focus *f) { return max2(f->off * f->off - chance(f), 0); }

static int can_be(const struct bird_focus *f, double x, double from, double h)
{
    const double turn = seen_at(f, TURNS), gate = TIGHT * f->gate;

    return mag(x - from) <= f->steep * f->size + root(gate * gate + square(SIGMAS) * late(f) + 3 * h * h * h * turn * turn);
}

static double leaves(const struct bird_focus *f, double ms)
{
    double left = 0, strays = 1;

    for (int j = 0; j < BIRD_WAYS; j++)
        left += f->likely[j] * (1 - ex((f->met - ms) / KEEPS_MS[f->as.fast][j]));
    for (int i = 0; i < f->doubts; i++)
        strays *= f->strays;
    return f->doubts ? left / (left + strays) : 0;
}

static int flies_off(const struct bird_focus *f) { return mag(f->is.v) > seen_at(f, WALKS) + SIGMAS * root(f->is.vv); }

static int returns(const struct bird_focus *f, double x, double ms)
{
    return can_be(f, x, f->from, (ms - f->left) / 1000) && f->side * (x - f->from) <= f->steep * f->size + TIGHT * f->gate;
}

static int agrees(const struct bird_focus *f, double d, double n) { return f->doubts && mag(d - f->other.x) <= GATE * root(f->other.xx + n); }

static void casts_doubt(struct bird_focus *f, double ms, double d, double n)
{
    struct bird_way *o = &f->other;

    if (agrees(f, d, n)) {
        f->luck *= min2(GATE * root(o->xx + n) / finds_to(f), 1);
        reads(o, d, n);
        f->doubts++;
        f->against = 0;
    } else if (!f->doubts || ++f->against > 1) {
        *o = way_from(f, d, n);
        f->itself = can_be(f, d, f->is.x, (ms - f->met) / 1000) || (f->side && returns(f, d, ms));
        f->since = ms;
        f->doubts = 1;
        f->luck = 1;
        f->against = 0;
    }
}

static int jumped(struct bird_focus *f, double ms, double d, double n, double most)
{
    const struct bird_way *o = &f->other;
    double wait;
    int bird;

    casts_doubt(f, ms, d, n);
    bird = f->itself || (moves_itself(o) && ms - f->flew < f->as.wait);
    wait = !bird && (f->as.sure || (o->x > f->is.x && !f->as.looked)) ? f->as.wait : 0;
    return f->luck < BY_CHANCE && o->x <= most && ms - (f->read.centre && f->centred > 0 ? f->centred : f->since) >= wait ? bird ? 1 : -1 : 0;
}

static void starts_over(struct bird_focus *f, double d, double errs)
{
    if (mag(d - f->way[BIRD_SITS].x) <= SIGMAS * root(f->way[BIRD_SITS].xx + errs * errs)) {
        f->young = 0;
        return;
    }
    f->young--;
    f->started = f->doubts = 0;
    unsaid(f);
}

static void goes_back(struct bird_focus *f, double h)
{
    for (int j = 0; j < BIRD_WAYS; j++)
        f->way[j].x -= f->way[j].v * h;
    f->is.x -= f->is.v * h;
    f->other.x -= f->doubts ? f->other.v * h : 0;
}

int bird_follow(struct bird_focus *f, double ms, double sent, const struct bird_read *read, struct bird_reach reach, double *out)
{
    const double since = (ms - f->t) / 1000, h = max2(since, 0), d = read->d / 256.;
    const int ok = read->d != BIRD_INVALID;
    double n, beyond, gate, least;
    int what, cover, near, alone, turned = 0;

    if (ok && f->started && f->young)
        starts_over(f, d, bird_errs(f, read));
    if (ok) {
        f->read = *read;
        scatters(f, ms, d);
    } else
        f->read.spread = read->spread;
    n = square(f->read.spread);
    beyond = reach.far / 256 + SIGMAS * f->read.spread;
    f->t = ms;
    out[0] = ok ? read->d : sent;
    out[1] = 0;
    if (!f->started) {
        if (ok)
            bird_follow_from(f, ms, d, f->read.spread);
        return ok && f->young < YOUNG;
    }
    f->flew = f->flies ? ms : f->flew;
    if (since < 0)
        goes_back(f, -since);
    forecast(f, h);
    if (f->doubts)
        goes(f, &f->other, h, f->as.swing);
    gate = GATE * root(f->is.xx + n);
    if (!f->doubts)
        f->gate = gate;
    if (f->as.sure)
        gate = TIGHT * min2(f->gate, gate);
    cover = ok && ((f->as.sure && f->as.covered && d < f->is.x - gate) || d < reach.near / 256 - SIGMAS * f->read.spread);
    near = ok && !cover && d <= beyond && mag(d - f->is.x) <= gate;
    alone = near && mag(d - f->is.x) > GATE * root(f->held + n) && !agrees(f, d, n);
    if (alone)
        casts_doubt(f, ms, d, n);
    else if (near) {
        f->doubts = agrees(f, d, n) ? 0 : f->doubts;
        sets_pace(f, h);
        f->off += f->pace * (d - f->is.x - f->off);
        opens(f, max2(f->off * f->off - square(SIGMAS) / 2 * chance(f), 0));
        weighs(f, d, n);
        f->centred = read->centre ? ms : f->centred;
        f->doubts = 0;
        meets(f, ms);
        if (returns(f, f->is.x, ms) || flies_off(f))
            f->side = 0;
    } else if (ok && !cover && (what = jumped(f, ms, d, n, beyond))) {
        turned = 1;
        if (!f->side && what < 0 && f->as.sure && f->as.own) {
            f->side = f->other.x < f->is.x ? -1 : 1;
            f->from = f->is.x;
            f->left = ms;
        } else if (returns(f, f->other.x, ms))
            f->side = 0;
        starts(f, f->other);
        meets(f, ms);
        f->doubts = 0;
        f->off = 0;
    } else if (ok && !cover) {
        const double left = leaves(f, ms);

        for (int j = 0; j < BIRD_WAYS; j++)
            f->way[j].v *= 1 - left;
        f->is = blend(f->way, f->likely);
    }
    out[0] = sent;
    least = max2(f->still, UNSURE * f->likely[0] * root(f->is.xx));
    if (mag(f->is.x - sent / 256) > least || mag(f->is.v) * .05 > least) {
        out[0] = f->is.x * 256;
        out[1] = f->is.v * 256 / 1000;
    }
    return turned;
}

void bird_lens(struct bird_focus *f, double number, double large, double extends, double step)
{
    f->sharp = SHARP * clip(number, 1, 64);
    f->still = max2(DEADBAND * f->sharp, step / 2);
    f->large = large;
    f->extends = extends;
    if (f->known <= NOISE_TRUST) {
        f->noise = f->read.spread = max2(f->sharp, NOISE_LEAST);
        f->said = square(f->noise);
    }
    leans(f);
}

static double errs_of(const struct bird_focus *f, const struct bird_way *w) { return root(w->xx + f->read.blind + late(f)); }

int bird_in_focus(const struct bird_focus *f, double ms, double ago, double lens, int was)
{
    struct bird_way way[BIRD_WAYS], is;
    double s;

    for (int j = 0; j < BIRD_WAYS; j++)
        way[j] = f->way[j];
    is = all_go(f, way, f->likely, max2(ago, 0) / 1000);
    s = errs_of(f, &is);
    return f->started && !f->side && leaves(f, ms) <= WRONG && max2(mag(is.x - lens), .4 * s) + (was ? SURE_STAYS : SURE) * s <= f->sharp;
}

int bird_reached(const struct bird_focus *f, double lens) { return f->started && !f->doubts && mag(f->is.x - lens) <= f->sharp; }

struct bird_reach bird_keeps(const struct bird_focus *f, double ms)
{
    const double h = (ms - f->met) / 1000, turn = seen_at(f, TURNS), gate = TIGHT * f->gate, from = f->side ? f->from : f->is.x;
    const double off = f->steep * f->size + root(gate * gate + square(SIGMAS) * late(f) + 3 * h * h * h * turn * turn);

    if (ms - f->met >= f->as.wait)
        return (struct bird_reach){ -ANYWHERE, ANYWHERE };
    return (struct bird_reach){ min2(f->is.x, from) - off, max2(f->is.x, from) + off };
}

int bird_finds_in(const struct bird_focus *f, struct bird_reach where) { return where.far - where.near <= 2 * finds_to(f); }

int bird_on_its_way(const struct bird_focus *f, double lens, double moved) { return f->started && mag(moved) > f->still && moved * (f->is.x - lens) > 0 && mag(f->is.x - lens) > finds_to(f); }

int bird_within_sight(const struct bird_focus *f, double lens) { return f->started && mag(f->is.x - lens) + SIGMAS * errs_of(f, &f->is) <= finds_to(f); }

void bird_focus_start(struct bird_focus *f)
{
    clear(f, __builtin_offsetof(struct bird_focus, map));
    f->can = (struct bird_reach){ -ANYWHERE, ANYWHERE };
    f->bare = (struct bird_reach){ 0, 0 };
    f->known = NOISE_TRUST;
    f->young = YOUNG;
    bird_lens(f, 1, 1, 0, 0);
    f->strays = ASTRAY;
    f->weighed = 1 / ASTRAY;
    f->as.swing = SWING;
    f->as.own = 1;
    f->pace = 1;
}
