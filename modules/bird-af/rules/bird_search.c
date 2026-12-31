/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_inside.h"

#define LOOKS_MOST (LOOKS_FIRST * LOOKS_DARK)

static int stands_at(const struct bird_focus *f, double lens, double x) { return mag(lens - x) <= 2 * f->still; }

static double looks(const struct bird_search *q, const struct bird_focus *f) { return min2(LOOKS_FIRST * max2(square(f->noise / f->sharp), 1) * (1 << q->slower), LOOKS_MOST); }
static double pace(const struct bird_search *q, const struct bird_focus *f) { return max2(2 * finds_to(f) / looks(q, f), 2 * f->still) / q->each; }

int bird_searches(const struct bird_search *q) { return q->phase == BIRD_SEARCH_OUT || q->phase == BIRD_SEARCH_ACROSS; }
int bird_search_over(const struct bird_search *q) { return q->phase == BIRD_SEARCH_OVER; }

void bird_search_ends(struct bird_search *q)
{
    q->phase = BIRD_SEARCH_OFF;
    q->run = q->slower = q->claims = 0;
    q->trusts = 0;
}

void bird_search_hears(struct bird_search *q, const struct bird_focus *f, double ms, int what)
{
    const double each = ms - q->heard;

    if (what == BIRD_ZOOMS)
        q->run = 0;
    if (what == BIRD_PASSED || what == BIRD_ZOOMS)
        return;
    if (each != 0 && mag(each) <= EACH_MOST)
        q->each += (each - q->each) / KEPT;
    q->heard = ms;
    if (what == BIRD_MISSED && !q->run)
        q->way = f->started && mag(f->is.v) > SIGMAS * root(f->is.vv) ? f->is.v : 0;
    q->run = what == BIRD_MISSED ? q->run + 1 : 0;
}

int bird_search_due(const struct bird_search *q, const struct bird_focus *f, int unread) { return q->run >= looks(q, f) * (unread ? 1 : 2); }

void bird_search_begins(struct bird_search *q, const struct bird_focus *f, double lens, struct bird_ends ends, int slow)
{
    q->phase = BIRD_SEARCH_OUT;
    q->times++;
    q->slower = slow;
    q->claims = 0;
    q->stood = q->trusts = 0;
    q->back = f->started ? f->is.x : lens;
    q->begun = q->at = q->was = lens;
    q->side = q->way ? q->way < 0 ? -1 : 1 : ends.known && lens - ends.low < ends.high - lens ? -1 : 1;
}

int bird_search_finds(struct bird_search *q, const struct bird_focus *f, double lens, const struct bird_read *r)
{
    const double d = r->d / 256., errs = SIGMAS * bird_errs(f, r), passed = q->side * (lens - d);
    const int n = imin(q->claims, BIRD_CLAIMS);
    double chance = q->claims + 1, wide = 0;
    int same = 0;

    for (int i = 0; i < n; i++) {
        const double most = max2(errs, q->claim[i].errs);

        if (mag(q->claim[i].x - d) <= most) {
            wide = max2(wide, most);
            same++;
        }
    }
    for (int i = 0; i < same; i++)
        chance *= min2(wide / finds_to(f), 1) * (n - i) / (i + 1);
    q->claim[q->claims++ % BIRD_CLAIMS] = (struct bird_claim){ d, errs };
    q->trusts = STANDS * q->each + (passed > 0 ? q->order + passed / pace(q, f) : 0);
    return same && chance < BY_CHANCE;
}

static int leg_ends(const struct bird_search *q, const struct bird_focus *f, double lens, double end, int known)
{
    return stands_at(f, lens, end) || ((q->at == end || !known) && q->stood > q->order + STANDS * q->each);
}

static void next_leg(struct bird_search *q, const struct bird_focus *f, double lens)
{
    q->side = -q->side;
    q->stood = 0;
    q->at = lens;
    if (q->phase == BIRD_SEARCH_OUT)
        q->phase = BIRD_SEARCH_ACROSS;
    else if (looks(q, f) < LOOKS_MOST) {
        q->slower++;
        q->begun = lens;
    } else
        q->phase = BIRD_SEARCH_OVER;
}

static double sweeps(struct bird_search *q, const struct bird_focus *f, double h, double lens, double end)
{
    const struct bird_claim *says = q->claim + (q->claims + BIRD_CLAIMS - 1) % BIRD_CLAIMS;
    const double fast = pace(q, f), from = q->side * (q->at - lens) > 0 ? q->at : lens, to = from + q->side * fast * h, most = lens + q->side * fast * (h + q->order);

    q->at = q->side < 0 ? max2(max2(to, most), end) : min2(min2(to, most), end);
    if (q->trusts > 0 && q->side * (q->at - says->x) >= 0 && q->side * (lens - says->x) <= finds_to(f)) {
        q->at = says->x;
        return 0;
    }
    return q->at == end ? 0 : q->side * fast;
}

void bird_search_goes(struct bird_search *q, const struct bird_focus *f, double h, double lens, struct bird_ends ends, double *out)
{
    const double end = q->side < 0 ? ends.low : ends.high;

    out[1] = 0;
    q->stood = mag(lens - q->was) <= f->still && !stands_at(f, lens, q->at) ? q->stood + h : 0;
    q->was = lens;
    if (bird_searches(q)) {
        if (leg_ends(q, f, lens, end, ends.known))
            next_leg(q, f, lens);
        else if (q->phase == BIRD_SEARCH_ACROSS && q->side * (q->begun - lens) > 0)
            q->at = q->begun + q->side * pace(q, f) * q->each;
        else
            out[1] = sweeps(q, f, h, lens, end);
    }
    q->trusts = max2(q->trusts - h, 0);
    out[0] = bird_searches(q) ? q->at : q->back;
}
