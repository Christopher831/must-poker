#include "game/holdem.h"
#include "game/eval.h"

#include <string.h>

/* 盲注级别 {小盲, 大盲}；超过最后一级后每级翻倍 */
static const uint32_t BLINDS[][2] = {
    { 10, 20 }, { 15, 30 }, { 25, 50 }, { 50, 100 }, { 75, 150 },
    { 100, 200 }, { 150, 300 }, { 200, 400 }, { 300, 600 }, { 500, 1000 }
};
#define NLEVELS ((int)(sizeof BLINDS / sizeof BLINDS[0]))

const char *hm_action_name(int action)
{
    switch (action) {
    case HM_FOLD:    return "弃牌";
    case HM_CHECK:   return "过牌";
    case HM_CALL:    return "跟注";
    case HM_BET:     return "下注";
    case HM_RAISE:   return "加注";
    case HM_ALLIN:   return "全下";
    case HM_POST_SB: return "小盲";
    case HM_POST_BB: return "大盲";
    default:         return "?";
    }
}

const char *hm_strerror(int err)
{
    switch (err) {
    case HM_OK:                return "成功";
    case HM_E_NOT_YOUR_TURN:   return "还没轮到你";
    case HM_E_CANNOT_CHECK:    return "前面有人下注，不能过牌";
    case HM_E_NOTHING_TO_CALL: return "没有需要跟的注，可以过牌";
    case HM_E_CANNOT_RAISE:    return "现在不能加注，只能跟注或弃牌";
    case HM_E_TOO_SMALL:       return "低于最小下注额";
    case HM_E_TOO_BIG:         return "超过你的筹码";
    default:                   return "无效的动作";
    }
}

/* ---- 小工具 ---- */

static struct hm_event *emit(struct holdem *g, int type, int seat)
{
    /* 一次状态推进最多产生几十个事件，调用者每次都会取空；真满了就覆盖最后一个，不越界 */
    if (g->nev >= HM_EVENTS)
        g->nev = HM_EVENTS - 1;
    struct hm_event *e = &g->ev[g->nev++];
    memset(e, 0, sizeof *e);
    e->type = type;
    e->seat = seat;
    if (seat >= 0) {
        e->stack = g->seat[seat].stack;
        e->street_bet = g->seat[seat].street_bet;
    }
    e->pot = hm_pot(g);
    e->nboard = g->nboard;
    return e;
}

static int can_act(const struct hm_seat *s) { return s->in_hand && !s->allin; }

static int count_in_hand(const struct holdem *g)
{
    int n = 0;
    for (int i = 0; i < g->nseats; i++)
        n += g->seat[i].in_hand;
    return n;
}

static int count_can_act(const struct holdem *g)
{
    int n = 0;
    for (int i = 0; i < g->nseats; i++)
        n += can_act(&g->seat[i]);
    return n;
}

static int next_alive(const struct holdem *g, int from)
{
    for (int k = 1; k <= g->nseats; k++) {
        int s = (from + k) % g->nseats;
        if (g->seat[s].alive)
            return s;
    }
    return -1;
}

int hm_alive(const struct holdem *g)
{
    int n = 0;
    for (int i = 0; i < g->nseats; i++)
        n += g->seat[i].alive;
    return n;
}

int hm_over(const struct holdem *g) { return !g->hand_active && hm_alive(g) <= 1; }

uint32_t hm_pot(const struct holdem *g)
{
    uint32_t t = 0;
    for (int i = 0; i < g->nseats; i++)
        t += g->seat[i].hand_bet;
    return t;
}

uint32_t hm_total(const struct holdem *g)
{
    uint32_t t = g->forfeited;
    for (int i = 0; i < g->nseats; i++)
        t += g->seat[i].stack + g->seat[i].hand_bet;
    return t;
}

uint32_t hm_prize(int nplayers, int place, uint32_t buyin)
{
    uint32_t pool = (uint32_t)nplayers * buyin;
    if (nplayers <= 3)                         /* 三人以内赢家通吃 */
        return place == 1 ? pool : 0;
    uint32_t second = pool * 3 / 10;           /* 四人以上 7 : 3 */
    return place == 1 ? pool - second : place == 2 ? second : 0;
}

/* 筹码从玩家面前进入底池，不够就有多少放多少（全下） */
static uint32_t put_chips(struct hm_seat *s, uint32_t want)
{
    uint32_t amt = want < s->stack ? want : s->stack;
    s->stack -= amt;
    s->street_bet += amt;
    s->hand_bet += amt;
    if (s->stack == 0)
        s->allin = 1;
    return amt;
}

/* seat 需要跟到多少。只剩他一个人还能动时，跟到其他人的最高下注即可：
 * 比如大盲只剩 5 块全下，小盲已经放了 10，就没有再补到大盲 20 的必要。 */
static uint32_t call_target(const struct holdem *g, int seat)
{
    if (count_can_act(g) >= 2)
        return g->current_bet;
    uint32_t m = 0;
    for (int i = 0; i < g->nseats; i++)
        if (i != seat && g->seat[i].in_hand && g->seat[i].street_bet > m)
            m = g->seat[i].street_bet;
    return m;
}

static int needs_action(const struct holdem *g, int seat)
{
    const struct hm_seat *s = &g->seat[seat];
    if (!can_act(s))
        return 0;
    if (s->street_bet < call_target(g, seat))
        return 1;
    return !s->acted && count_can_act(g) >= 2;
}

/* ---- 一手牌的结束 ---- */

static void award(struct holdem *g, int seat, uint32_t amount, int pot_index, int type)
{
    g->seat[seat].stack += amount;
    struct hm_event *e = emit(g, type, seat);
    e->amount = amount;
    e->a = pot_index;
}

/* 给一批同时出局的座位排名次：筹码少的名次靠后 */
static void eliminate(struct holdem *g, const int *out, int n, int nalive)
{
    int done[HM_SEATS] = { 0 };
    for (int k = 0; k < n; k++) {
        int worst = -1;
        for (int i = 0; i < n; i++)
            if (!done[i] && (worst < 0 ||
                             g->seat[out[i]].start_stack < g->seat[out[worst]].start_stack))
                worst = i;
        done[worst] = 1;
        struct hm_seat *s = &g->seat[out[worst]];
        s->alive = 0;
        s->place = nalive--;
        struct hm_event *e = emit(g, HM_EV_BUST, out[worst]);
        e->a = s->place;
    }
}

static void check_champion(struct holdem *g)
{
    if (hm_alive(g) != 1)
        return;
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].alive && g->seat[i].place == 0) {
            g->seat[i].place = 1;
            emit(g, HM_EV_GAME_END, i);
        }
}

void hm_drop_leavers(struct holdem *g)
{
    if (g->hand_active || hm_over(g))          /* 冠军已定，他再走也不改名次 */
        return;
    int out[HM_SEATS], n = 0;
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].alive && g->seat[i].leaving) {
            g->seat[i].start_stack = g->seat[i].stack;
            g->forfeited += g->seat[i].stack;
            g->seat[i].stack = 0;
            out[n++] = i;
        }
    eliminate(g, out, n, hm_alive(g));
    check_champion(g);
}

static void end_hand(struct holdem *g)
{
    g->hand_active = 0;
    g->to_act = -1;
    g->street = HM_SHOWDOWN;
    for (int i = 0; i < g->nseats; i++) {
        g->seat[i].hand_bet = 0;
        g->seat[i].street_bet = 0;
    }
    emit(g, HM_EV_HAND_END, -1);

    int out[HM_SEATS], n = 0;
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].alive && g->seat[i].stack == 0)
            out[n++] = i;
    eliminate(g, out, n, hm_alive(g));
    check_champion(g);
    hm_drop_leavers(g);
}

/* 分池。摊牌时按牌力；只剩一人没弃牌时他全拿。 */
static void settle(struct holdem *g)
{
    uint32_t contrib[HM_SEATS] = { 0 };
    int live[HM_SEATS] = { 0 }, contested = count_in_hand(g) > 1;
    for (int i = 0; i < g->nseats; i++) {
        contrib[i] = g->seat[i].hand_bet;
        live[i] = g->seat[i].in_hand;
    }
    struct side_pot pots[POT_MAX];
    int npots = pots_build(contrib, live, g->nseats, pots);

    /* 最后一层只有一个人有资格，且别人一分钱没放进这一层 → 那是没人跟的多余下注 */
    int back = -1;
    uint32_t extra = 0;
    if (npots > 0 && pots[npots - 1].n == 1) {
        int s = pots[npots - 1].eligible[0];
        uint32_t others = 0;
        for (int i = 0; i < g->nseats; i++)
            if (i != s && contrib[i] > others)
                others = contrib[i];
        if (contrib[s] > others) {
            back = s;
            extra = contrib[s] - others;
            pots[npots - 1].amount -= extra;
        }
    }

    /* 先算出每个池归谁，再发事件：摊牌的消息要排在分池前面，却得先知道谁赢了、必须亮牌 */
    int win[POT_MAX][HM_SEATS], nw[POT_MAX] = { 0 };
    for (int p = 0; p < npots; p++) {
        if (pots[p].amount == 0)
            continue;
        uint32_t best = 0;
        for (int k = 0; k < pots[p].n; k++)
            if (g->seat[pots[p].eligible[k]].hand_value > best)
                best = g->seat[pots[p].eligible[k]].hand_value;
        /* 从庄家下家开始数，除不尽的零头先给靠前的人 */
        for (int k = 1; k <= g->nseats; k++) {
            int s = (g->button + k) % g->nseats;
            for (int j = 0; j < pots[p].n; j++)
                if (pots[p].eligible[j] == s && g->seat[s].hand_value == best) {
                    win[p][nw[p]++] = s;
                    if (contested && pots[p].n > 1)      /* 这个池只有他有资格，就没人要和他比 */
                        g->seat[s].must_show = 1;
                }
        }
    }
    if (contested)
        emit(g, HM_EV_SHOWDOWN, -1);

    for (int i = 0; i < g->nseats; i++)         /* 钱先从“已下注”里清掉，再按池发回，避免重复计数 */
        g->seat[i].hand_bet = g->seat[i].street_bet = 0;
    if (back >= 0)
        award(g, back, extra, npots - 1, HM_EV_UNCALLED);
    for (int p = 0; p < npots; p++) {
        if (nw[p] == 0)
            continue;
        uint32_t share = pots[p].amount / (uint32_t)nw[p];
        uint32_t odd = pots[p].amount % (uint32_t)nw[p];
        for (int k = 0; k < nw[p]; k++)
            award(g, win[p][k], share + ((uint32_t)k < odd ? 1 : 0), p, HM_EV_POT);
    }
    end_hand(g);
}

static void showdown(struct holdem *g)
{
    g->street = HM_SHOWDOWN;
    for (int i = 0; i < g->nseats; i++) {
        struct hm_seat *s = &g->seat[i];
        if (!s->in_hand)
            continue;
        card_t c[7];
        memcpy(c, s->hole, 2);
        memcpy(c + 2, g->board, 5);
        s->hand_value = eval_best(c, 7);
    }
    settle(g);
}

/* ---- 推进 ---- */

static void deal_street(struct holdem *g)
{
    int n = g->street == HM_PREFLOP ? 3 : 1;
    g->street++;
    for (int i = 0; i < n; i++)
        g->board[g->nboard++] = deck_draw(&g->deck);
    for (int i = 0; i < g->nseats; i++) {
        g->seat[i].street_bet = 0;
        g->seat[i].acted = 0;
    }
    g->current_bet = 0;
    g->min_raise = g->bb;
    struct hm_event *e = emit(g, HM_EV_STREET, -1);
    e->a = g->street;
}

/* 从 from 的下家开始找该行动的人；没有就发下一街；都发完就摊牌 */
static void advance(struct holdem *g, int from)
{
    for (;;) {
        if (count_in_hand(g) == 1) {
            settle(g);
            return;
        }
        for (int k = 1; k <= g->nseats; k++) {
            int s = (from + k) % g->nseats;
            if (needs_action(g, s)) {
                g->to_act = s;
                return;
            }
        }
        if (g->street == HM_RIVER) {
            showdown(g);
            return;
        }
        deal_street(g);
        from = g->button;
    }
}

void hm_init(struct holdem *g, int nseats, uint32_t stack, int hands_per_level,
             const struct rng *rng)
{
    memset(g, 0, sizeof *g);
    g->nseats = nseats;
    g->hands_per_level = hands_per_level > 0 ? hands_per_level : 8;
    g->rng = *rng;
    g->to_act = -1;
    g->button = nseats - 1;                    /* 第一手会先后移一位，变成 0 号座位 */
    g->street = HM_SHOWDOWN;
    for (int i = 0; i < nseats; i++) {
        g->seat[i].alive = 1;
        g->seat[i].stack = stack;
        g->seat[i].hole[0] = g->seat[i].hole[1] = CARD_NONE;
    }
}

static void post_blind(struct holdem *g, int seat, uint32_t amount, int action)
{
    uint32_t put = put_chips(&g->seat[seat], amount);
    struct hm_event *e = emit(g, HM_EV_ACTION, seat);
    e->a = action;
    e->amount = put;
}

int hm_start_hand(struct holdem *g)
{
    if (g->hand_active)
        return -1;
    hm_drop_leavers(g);
    if (hm_alive(g) < 2)
        return -1;

    g->hand_no++;
    g->level = (g->hand_no - 1) / g->hands_per_level;
    if (g->level < NLEVELS) {
        g->sb = BLINDS[g->level][0];
        g->bb = BLINDS[g->level][1];
    } else {
        int shift = g->level - (NLEVELS - 1);
        if (shift > 12)
            shift = 12;
        g->sb = BLINDS[NLEVELS - 1][0] << shift;
        g->bb = BLINDS[NLEVELS - 1][1] << shift;
    }

    g->hand_active = 1;
    g->street = HM_PREFLOP;
    g->nboard = 0;
    memset(g->board, CARD_NONE, sizeof g->board);
    for (int i = 0; i < g->nseats; i++) {
        struct hm_seat *s = &g->seat[i];
        s->in_hand = s->alive;
        s->allin = s->acted = 0;
        s->street_bet = s->hand_bet = 0;
        s->start_stack = s->stack;
        s->hand_value = 0;
        s->must_show = 0;
        s->hole[0] = s->hole[1] = CARD_NONE;
    }

    g->button = next_alive(g, g->button);
    /* 单挑规则：庄家下小盲，翻牌前先行动 */
    g->sb_seat = hm_alive(g) == 2 ? g->button : next_alive(g, g->button);
    g->bb_seat = next_alive(g, g->sb_seat);

    struct hm_event *e = emit(g, HM_EV_HAND_START, -1);
    e->a = g->button;
    e->b = g->sb_seat;
    e->c = g->bb_seat;

    g->current_bet = g->bb;
    g->min_raise = g->bb;
    post_blind(g, g->sb_seat, g->sb, HM_POST_SB);
    post_blind(g, g->bb_seat, g->bb, HM_POST_BB);

    deck_shuffle(&g->deck, &g->rng);
    for (int round = 0; round < 2; round++)
        for (int k = 1; k <= g->nseats; k++) {
            int s = (g->button + k) % g->nseats;
            if (g->seat[s].in_hand)
                g->seat[s].hole[round] = deck_draw(&g->deck);
        }
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].in_hand)
            emit(g, HM_EV_HOLE, i);

    advance(g, g->bb_seat);
    return 0;
}

/* ---- 玩家动作 ---- */

void hm_get_legal(const struct holdem *g, int seat, struct hm_legal *out)
{
    const struct hm_seat *s = &g->seat[seat];
    memset(out, 0, sizeof *out);

    uint32_t target = call_target(g, seat);
    out->to_call = target > s->street_bet ? target - s->street_bet : 0;
    if (out->to_call > s->stack)
        out->to_call = s->stack;
    out->can_check = out->to_call == 0;
    out->is_bet = g->current_bet == 0;
    out->max_to = s->street_bet + s->stack;
    out->min_to = g->current_bet + g->min_raise;
    if (out->min_to > out->max_to)
        out->min_to = out->max_to;             /* 不够最小加注额，只能全下 */
    /* 能加注的条件：没被“不足额全下”锁住；还有别人能回应；筹码多于跟注所需 */
    out->can_raise = !s->acted && count_can_act(g) >= 2 && out->max_to > g->current_bet;
}

static void raise_to(struct holdem *g, int seat, uint32_t to)
{
    uint32_t inc = to - g->current_bet;
    put_chips(&g->seat[seat], to - g->seat[seat].street_bet);
    if (inc >= g->min_raise) {
        /* 足额加注：其他人重新获得加注权 */
        g->min_raise = inc;
        for (int i = 0; i < g->nseats; i++)
            if (i != seat)
                g->seat[i].acted = 0;
    }
    /* 不足额的全下：已经表过态的人只能跟或弃（acted 保持为 1） */
    g->current_bet = to;
}

static int apply(struct holdem *g, int seat, int action, uint32_t amount, int is_auto)
{
    if (!g->hand_active || seat != g->to_act)
        return HM_E_NOT_YOUR_TURN;

    struct hm_seat *s = &g->seat[seat];
    struct hm_legal lg;
    hm_get_legal(g, seat, &lg);
    uint32_t before = s->hand_bet;

    switch (action) {
    case HM_FOLD:
        s->in_hand = 0;
        break;
    case HM_CHECK:
        if (!lg.can_check)
            return HM_E_CANNOT_CHECK;
        break;
    case HM_CALL:
        if (lg.can_check)
            return HM_E_NOTHING_TO_CALL;
        put_chips(s, lg.to_call);
        break;
    case HM_BET:
    case HM_RAISE:
        if (!lg.can_raise || (action == HM_BET) != lg.is_bet)
            return HM_E_CANNOT_RAISE;
        if (amount > lg.max_to)
            return HM_E_TOO_BIG;
        if (amount < lg.min_to)
            return HM_E_TOO_SMALL;
        raise_to(g, seat, amount);
        break;
    case HM_ALLIN:
        if (s->stack <= lg.to_call) {
            put_chips(s, s->stack);            /* 不够跟，全部放进去 */
        } else if (lg.can_raise) {
            raise_to(g, seat, lg.max_to);
        } else if (count_can_act(g) < 2) {
            action = HM_CALL;                  /* 对手都已全下，多放也没人能跟：等于跟注 */
            put_chips(s, lg.to_call);
        } else {
            return HM_E_CANNOT_RAISE;          /* 被不足额全下锁住，只能跟或弃 */
        }
        break;
    default:
        return HM_E_BAD_ACTION;
    }

    s->acted = 1;
    struct hm_event *e = emit(g, HM_EV_ACTION, seat);
    e->a = (s->allin && action != HM_FOLD && action != HM_CHECK) ? HM_ALLIN : action;
    e->amount = s->hand_bet - before;
    e->is_auto = is_auto;

    advance(g, seat);
    return HM_OK;
}

int hm_act(struct holdem *g, int seat, int action, uint32_t amount)
{
    if (seat < 0 || seat >= g->nseats)
        return HM_E_NOT_YOUR_TURN;
    return apply(g, seat, action, amount, 0);
}

void hm_auto(struct holdem *g)
{
    if (!g->hand_active || g->to_act < 0)
        return;
    struct hm_legal lg;
    hm_get_legal(g, g->to_act, &lg);
    apply(g, g->to_act, lg.can_check ? HM_CHECK : HM_FOLD, 0, 1);
}

int hm_dealt(const struct holdem *g, int seat)
{
    return seat >= 0 && seat < g->nseats && card_valid(g->seat[seat].hole[0]);
}

/* 正打到一半的这一手不算，下注退回各人。离场的人排在最后，其余按筹码多少。 */
void hm_abandon(struct holdem *g)
{
    for (int i = 0; i < g->nseats; i++) {
        g->seat[i].stack += g->seat[i].hand_bet;
        g->seat[i].hand_bet = g->seat[i].street_bet = 0;
    }
    g->hand_active = 0;
    g->to_act = -1;
    g->street = HM_SHOWDOWN;
    hm_drop_leavers(g);

    int top = -1, out[HM_SEATS], n = 0;
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].alive && (top < 0 || g->seat[i].stack > g->seat[top].stack))
            top = i;
    for (int i = 0; i < g->nseats; i++)
        if (g->seat[i].alive && i != top) {
            g->seat[i].start_stack = g->seat[i].stack;
            out[n++] = i;
        }
    eliminate(g, out, n, hm_alive(g));
    check_champion(g);
}

void hm_leave(struct holdem *g, int seat)
{
    if (seat >= 0 && seat < g->nseats && g->seat[seat].alive)
        g->seat[seat].leaving = 1;
}
