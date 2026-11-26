/* 白盒测试：牌型判定、边池、下注规则、筹码守恒 */
#include "game/cards.h"
#include "game/eval.h"
#include "game/holdem.h"
#include "game/pot.h"
#include "t.h"

#include <string.h>

static uint32_t ev(const char *s)
{
    card_t c[7];
    int n = 0;
    for (const char *p = s; *p; p += 2) {
        while (*p == ' ')
            p++;
        c[n++] = card_parse(p);
    }
    return eval_best(c, n);
}

/* 穷举全部 C(52,5) = 2598960 手牌，各牌型个数必须等于组合数学的精确值 */
static void eval_exhaustive(void)
{
    long cnt[9] = { 0 };
    card_t c[5];
    for (int a = 0; a < 48; a++)
        for (int b = a + 1; b < 49; b++)
            for (int d = b + 1; d < 50; d++)
                for (int e = d + 1; e < 51; e++)
                    for (int f = e + 1; f < 52; f++) {
                        c[0] = (card_t)a; c[1] = (card_t)b; c[2] = (card_t)d;
                        c[3] = (card_t)e; c[4] = (card_t)f;
                        cnt[eval_category(eval5(c))]++;
                    }
    CHECK_EQ(cnt[HAND_STRAIGHT_FLUSH], 40);
    CHECK_EQ(cnt[HAND_QUADS], 624);
    CHECK_EQ(cnt[HAND_FULL], 3744);
    CHECK_EQ(cnt[HAND_FLUSH], 5108);
    CHECK_EQ(cnt[HAND_STRAIGHT], 10200);
    CHECK_EQ(cnt[HAND_TRIPS], 54912);
    CHECK_EQ(cnt[HAND_TWO_PAIR], 123552);
    CHECK_EQ(cnt[HAND_PAIR], 1098240);
    CHECK_EQ(cnt[HAND_HIGH], 1302540);
}

static void eval_compare(void)
{
    CHECK(ev("As Ks Qs Js Ts") > ev("Ks Qs Js Ts 9s"));
    CHECK(strcmp(eval_name(ev("As Ks Qs Js Ts")), "皇家同花顺") == 0);
    CHECK(ev("Ah 2d 3c 4s 5h") < ev("2d 3c 4s 5h 6h"));        /* A2345 是最小的顺子 */
    CHECK(ev("Ah 2d 3c 4s 5h") > ev("Ah Ad Ac Ks Qh"));
    CHECK(ev("Ah Ad Ks Kh 2c") > ev("Ah Ad Qs Qh Kc"));        /* 两对比第二对 */
    CHECK(ev("Ah Ad Ks Kh 3c") > ev("As Ac Kd Kc 2c"));        /* 再比踢脚 */
    CHECK_EQ(ev("Ah Ad Ks Kh 3c"), ev("As Ac Kd Kc 3d"));      /* 花色不分大小 */
    CHECK(ev("2h 2d 2s Ah Ad") > ev("Ah Kh Qh Jh 9h"));        /* 葫芦 > 同花 */
    /* 七选五：公共牌就是最大的顺子，两人的底牌都用不上，平分 */
    CHECK_EQ(ev("As Kd Qh Jc Ts 2c 3d"), ev("As Kd Qh Jc Ts 4c 4d"));
    CHECK_EQ(eval_category(ev("9s 9d 9h 5c 5s 5d 2c")), HAND_FULL);   /* 两个三条当葫芦 */
    CHECK_EQ(eval_category(ev("2s 5s 9s Js Ks Kd Kh")), HAND_FLUSH);
    CHECK(card_parse("Xx") == CARD_NONE);
}

static void pots_layers(void)
{
    /* pot.c 注释里的例子 */
    uint32_t c[4] = { 100, 300, 500, 200 };
    int live[4] = { 1, 1, 1, 0 };
    struct side_pot p[POT_MAX];
    int n = pots_build(c, live, 4, p);
    CHECK_EQ(n, 3);
    CHECK_EQ(p[0].amount, 400); CHECK_EQ(p[0].n, 3);
    CHECK_EQ(p[1].amount, 500); CHECK_EQ(p[1].n, 2);
    CHECK_EQ(p[2].amount, 200); CHECK_EQ(p[2].n, 1); CHECK_EQ(p[2].eligible[0], 2);

    /* 弃牌的人放得比谁都多：钱不能消失 */
    uint32_t c2[3] = { 50, 400, 100 };
    int live2[3] = { 1, 0, 1 };
    n = pots_build(c2, live2, 3, p);
    uint32_t sum = 0;
    for (int i = 0; i < n; i++)
        sum += p[i].amount;
    CHECK_EQ(sum, 550);

    /* 大家一样多：只有一个池 */
    uint32_t c3[3] = { 100, 100, 100 };
    int live3[3] = { 1, 1, 1 };
    CHECK_EQ(pots_build(c3, live3, 3, p), 1);
}

static struct holdem G;

static void new_game(int n, uint32_t stack, uint64_t seed)
{
    struct rng r;
    rng_init_seed(&r, seed);
    hm_init(&G, n, stack, 8, &r);
}

static uint32_t won(int seat)          /* 本手 seat 一共收回多少 */
{
    uint32_t t = 0;
    for (int i = 0; i < G.nev; i++)
        if ((G.ev[i].type == HM_EV_POT || G.ev[i].type == HM_EV_UNCALLED) && G.ev[i].seat == seat)
            t += G.ev[i].amount;
    return t;
}

static int event_at(int type)          /* 第一次出现在第几个，-1 = 没有 */
{
    for (int i = 0; i < G.nev; i++)
        if (G.ev[i].type == type)
            return i;
    return -1;
}
static int has_event(int type) { return event_at(type) >= 0; }

static void heads_up_blinds(void)
{
    new_game(2, 1000, 1);
    CHECK_EQ(hm_start_hand(&G), 0);
    CHECK_EQ(G.button, 0);
    CHECK_EQ(G.sb_seat, 0);            /* 单挑：庄家下小盲 */
    CHECK_EQ(G.bb_seat, 1);
    CHECK_EQ(G.to_act, 0);             /* 翻牌前庄家先行动 */
    CHECK_EQ(hm_act(&G, 0, HM_CALL, 0), HM_OK);
    CHECK_EQ(G.to_act, 1);             /* 大盲有选择权 */
    CHECK_EQ(hm_act(&G, 1, HM_CHECK, 0), HM_OK);
    CHECK_EQ(G.street, HM_FLOP);
    CHECK_EQ(G.to_act, 1);             /* 翻牌后庄家后行动 */
}

static void turn_order_and_errors(void)
{
    new_game(4, 1000, 2);
    hm_start_hand(&G);                 /* 庄 0，小盲 1，大盲 2，3 号先行动 */
    CHECK_EQ(G.to_act, 3);
    CHECK_EQ(hm_act(&G, 0, HM_CALL, 0), HM_E_NOT_YOUR_TURN);
    CHECK_EQ(hm_act(&G, 99, HM_CALL, 0), HM_E_NOT_YOUR_TURN);
    CHECK_EQ(hm_act(&G, 3, HM_CHECK, 0), HM_E_CANNOT_CHECK);
    CHECK_EQ(hm_act(&G, 3, HM_BET, 100), HM_E_CANNOT_RAISE);     /* 已有大盲，该用 raise */
    CHECK_EQ(hm_act(&G, 3, HM_RAISE, 39), HM_E_TOO_SMALL);       /* 最少加到 40 */
    CHECK_EQ(hm_act(&G, 3, HM_RAISE, 1001), HM_E_TOO_BIG);
    CHECK_EQ(hm_act(&G, 3, HM_RAISE, 0xFFFFFFFFu), HM_E_TOO_BIG);
    CHECK_EQ(hm_act(&G, 3, 77, 0), HM_E_BAD_ACTION);
    CHECK_EQ(hm_act(&G, 3, HM_POST_BB, 0), HM_E_BAD_ACTION);     /* 不能假装下盲注 */
    CHECK_EQ(G.to_act, 3);             /* 非法动作不改变状态 */
    CHECK_EQ(hm_total(&G), 4000);
    CHECK_EQ(hm_act(&G, 3, HM_RAISE, 60), HM_OK);                /* 加注幅度 40 */
    CHECK_EQ(hm_act(&G, 0, HM_RAISE, 99), HM_E_TOO_SMALL);       /* 再加注至少到 100 */
    CHECK_EQ(hm_act(&G, 0, HM_RAISE, 100), HM_OK);
    CHECK_EQ(hm_act(&G, 1, HM_FOLD, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 2, HM_FOLD, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 3, HM_CALL, 0), HM_OK);
    CHECK_EQ(G.street, HM_FLOP);
    CHECK_EQ(hm_pot(&G), 230);         /* 100+100+10+20 */
}

static void fold_out_returns_uncalled(void)
{
    new_game(3, 1000, 3);
    hm_start_hand(&G);                 /* 庄 0，小盲 1，大盲 2，庄先行动 */
    G.nev = 0;
    hm_act(&G, 0, HM_RAISE, 200);
    hm_act(&G, 1, HM_FOLD, 0);
    hm_act(&G, 2, HM_FOLD, 0);
    CHECK(!G.hand_active);
    CHECK(!has_event(HM_EV_SHOWDOWN)); /* 没摊牌，底牌不公开 */
    CHECK_EQ(G.seat[0].must_show, 0);  /* 别人都弃了，赢家也不用亮 */
    CHECK_EQ(won(0), 230);             /* 退还 180 + 赢 50 */
    CHECK_EQ(G.seat[0].stack, 1030);
    CHECK_EQ(hm_total(&G), 3000);
}

static void short_allin_does_not_reopen(void)
{
    new_game(3, 1000, 4);
    G.seat[2].stack = 150;             /* 大盲只有 150 */
    hm_start_hand(&G);                 /* 庄 0 先行动 */
    CHECK_EQ(hm_act(&G, 0, HM_RAISE, 100), HM_OK);      /* 加注幅度 80 */
    CHECK_EQ(hm_act(&G, 1, HM_CALL, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 2, HM_ALLIN, 0), HM_OK);        /* 全下到 150，只多了 50 < 80 */
    struct hm_legal lg;
    CHECK_EQ(G.to_act, 0);
    hm_get_legal(&G, 0, &lg);
    CHECK_EQ(lg.to_call, 50);
    CHECK_EQ(lg.can_raise, 0);         /* 0 号已表过态，只能跟或弃 */
    CHECK_EQ(hm_act(&G, 0, HM_RAISE, 500), HM_E_CANNOT_RAISE);
    CHECK_EQ(hm_act(&G, 0, HM_ALLIN, 0), HM_E_CANNOT_RAISE);
    CHECK_EQ(hm_act(&G, 0, HM_CALL, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 1, HM_CALL, 0), HM_OK);
    CHECK_EQ(G.street, HM_FLOP);
    CHECK_EQ(G.to_act, 1);             /* 2 号已全下，不再行动 */
}

static void full_allin_reopens(void)
{
    new_game(3, 1000, 5);
    G.seat[2].stack = 400;
    hm_start_hand(&G);
    hm_act(&G, 0, HM_RAISE, 100);
    hm_act(&G, 1, HM_CALL, 0);
    hm_act(&G, 2, HM_ALLIN, 0);        /* 到 400，多了 300 ≥ 80，足额 */
    struct hm_legal lg;
    hm_get_legal(&G, 0, &lg);
    CHECK_EQ(lg.can_raise, 1);
    CHECK_EQ(lg.min_to, 700);
}

static void three_way_side_pot(void)
{
    new_game(3, 1000, 6);
    G.seat[0].stack = 100;
    G.seat[1].stack = 300;
    G.seat[2].stack = 1000;
    hm_start_hand(&G);
    /* 指定底牌与公共牌：0 号最大，1 号次之，2 号最小 */
    G.seat[0].hole[0] = card_parse("As"); G.seat[0].hole[1] = card_parse("Ad");
    G.seat[1].hole[0] = card_parse("Ks"); G.seat[1].hole[1] = card_parse("Kd");
    G.seat[2].hole[0] = card_parse("Qs"); G.seat[2].hole[1] = card_parse("Qd");
    const char *board[5] = { "2c", "7h", "9d", "3s", "Jc" };
    for (int i = 0; i < 5; i++)
        G.deck.c[G.deck.pos + i] = card_parse(board[i]);
    G.nev = 0;
    CHECK_EQ(hm_act(&G, 0, HM_ALLIN, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 1, HM_ALLIN, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 2, HM_ALLIN, 0), HM_OK);
    CHECK(!G.hand_active);             /* 全下后自动发完公共牌并摊牌 */
    CHECK(has_event(HM_EV_SHOWDOWN));
    CHECK_EQ(G.seat[0].stack, 300);    /* 主池 100×3 */
    CHECK_EQ(G.seat[1].stack, 400);    /* 边池 200×2 */
    CHECK_EQ(G.seat[2].stack, 700);    /* 多出的 700 退还 */
    CHECK_EQ(hm_total(&G), 1400);
    CHECK_EQ(G.seat[0].must_show, 1);  /* 赢主池、赢边池的要亮，没赢的不用 */
    CHECK_EQ(G.seat[1].must_show, 1);
    CHECK_EQ(G.seat[2].must_show, 0);
    CHECK(event_at(HM_EV_SHOWDOWN) < event_at(HM_EV_POT));   /* 先摊牌再分池 */
}

/* 筹码最多的先全下，牌却最小：多出来的退还给他，这不算赢，他不用亮牌 */
static void uncalled_bet_needs_no_show(void)
{
    new_game(3, 1000, 6);
    G.seat[1].stack = 300;
    G.seat[2].stack = 100;
    hm_start_hand(&G);
    G.seat[0].hole[0] = card_parse("Qs"); G.seat[0].hole[1] = card_parse("Qd");
    G.seat[1].hole[0] = card_parse("Ks"); G.seat[1].hole[1] = card_parse("Kd");
    G.seat[2].hole[0] = card_parse("As"); G.seat[2].hole[1] = card_parse("Ad");
    const char *board[5] = { "2c", "7h", "9d", "3s", "Jc" };
    for (int i = 0; i < 5; i++)
        G.deck.c[G.deck.pos + i] = card_parse(board[i]);
    G.nev = 0;
    for (int i = 0; i < 3; i++)
        CHECK_EQ(hm_act(&G, i, HM_ALLIN, 0), HM_OK);
    CHECK(!G.hand_active);
    CHECK_EQ(G.seat[0].stack, 700);
    CHECK_EQ(G.seat[1].stack, 400);
    CHECK_EQ(G.seat[2].stack, 300);
    CHECK(event_at(HM_EV_SHOWDOWN) >= 0);      /* 先摊牌，再退钱，最后分池 */
    CHECK(event_at(HM_EV_SHOWDOWN) < event_at(HM_EV_UNCALLED));
    CHECK(event_at(HM_EV_UNCALLED) < event_at(HM_EV_POT));
    CHECK(!G.seat[0].must_show && G.seat[1].must_show && G.seat[2].must_show);
}

/* 甲全下 100，乙、丙在边池里继续打，丙弃牌：边池只剩乙有资格，没人要和他比。
 * 主池甲赢 → 只有甲必须亮牌。 */
static void uncontested_side_pot_needs_no_show(void)
{
    new_game(3, 1000, 11);
    G.seat[0].stack = 100;
    hm_start_hand(&G);                 /* 庄 0 先行动 */
    G.seat[0].hole[0] = card_parse("As"); G.seat[0].hole[1] = card_parse("Ad");
    G.seat[1].hole[0] = card_parse("Ks"); G.seat[1].hole[1] = card_parse("Kd");
    G.seat[2].hole[0] = card_parse("Qs"); G.seat[2].hole[1] = card_parse("Qd");
    const char *board[5] = { "2c", "7h", "9d", "3s", "Jc" };
    for (int i = 0; i < 5; i++)
        G.deck.c[G.deck.pos + i] = card_parse(board[i]);
    CHECK_EQ(hm_act(&G, 0, HM_ALLIN, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 1, HM_RAISE, 300), HM_OK);
    CHECK_EQ(hm_act(&G, 2, HM_CALL, 0), HM_OK);
    CHECK_EQ(hm_act(&G, 1, HM_BET, 200), HM_OK);
    G.nev = 0;
    CHECK_EQ(hm_act(&G, 2, HM_FOLD, 0), HM_OK);
    CHECK(!G.hand_active);
    CHECK(has_event(HM_EV_SHOWDOWN));
    CHECK_EQ(G.seat[0].stack, 300);
    CHECK_EQ(G.seat[1].stack, 1100);   /* 边池 400 + 退还 200 + 剩下 500 */
    CHECK_EQ(G.seat[0].must_show, 1);
    CHECK_EQ(G.seat[1].must_show, 0);
    CHECK_EQ(G.seat[2].must_show, 0);
    CHECK_EQ(hm_start_hand(&G), 0);
    CHECK_EQ(G.seat[0].must_show, 0);  /* 下一手重新来 */
}

static void split_pot_odd_chip(void)
{
    new_game(3, 1000, 7);
    hm_start_hand(&G);                 /* 庄 0，小盲 1，大盲 2 */
    G.seat[0].hole[0] = card_parse("2c"); G.seat[0].hole[1] = card_parse("3c");
    G.seat[2].hole[0] = card_parse("2d"); G.seat[2].hole[1] = card_parse("3d");
    const char *board[5] = { "As", "Kd", "Qh", "Jc", "Ts" };
    for (int i = 0; i < 5; i++)
        G.deck.c[G.deck.pos + i] = card_parse(board[i]);
    hm_act(&G, 0, HM_RAISE, 41);
    hm_act(&G, 1, HM_FOLD, 0);         /* 小盲的 10 留在池里 */
    hm_act(&G, 2, HM_CALL, 0);
    G.seat[1].hand_bet += 1; G.seat[1].stack -= 1;   /* 凑成奇数 93，验证零头 */
    while (G.hand_active)
        hm_auto(&G);
    CHECK_EQ(G.seat[0].stack + G.seat[2].stack, 1000 - 41 + 1000 - 41 + 93);
    CHECK_EQ(G.seat[2].stack - G.seat[0].stack, 1);  /* 零头给庄家左手边第一个赢家 */
    CHECK(G.seat[0].must_show && G.seat[2].must_show && !G.seat[1].must_show);   /* 平分的都要亮 */
    CHECK_EQ(hm_total(&G), 3000);
}

static void short_blind_no_pointless_call(void)
{
    new_game(2, 1000, 8);
    G.seat[1].stack = 5;               /* 大盲只剩 5 */
    hm_start_hand(&G);                 /* 庄 0 小盲 10，对手全下 5：没必要再补，直接发到底 */
    CHECK(!G.hand_active);
    CHECK_EQ(hm_total(&G), 1005);
}

static void leavers_are_dropped(void)
{
    new_game(3, 1000, 9);
    hm_start_hand(&G);
    hm_leave(&G, 0);
    CHECK(G.seat[0].alive);            /* 手牌进行中不动 */
    hm_auto(&G);                       /* 轮到 0 号：自动弃牌 */
    CHECK_EQ(G.seat[0].in_hand, 0);
    hm_act(&G, 1, HM_FOLD, 0);
    CHECK(!G.hand_active);
    CHECK_EQ(G.seat[0].alive, 0);
    CHECK_EQ(G.seat[0].place, 3);
    CHECK_EQ(hm_total(&G), 3000);      /* forfeited 记了账 */
    hm_leave(&G, 1);
    hm_drop_leavers(&G);
    CHECK(hm_over(&G));
    CHECK_EQ(G.seat[2].place, 1);
    CHECK_EQ(hm_start_hand(&G), -1);
    hm_leave(&G, 2);                   /* 冠军已定才走：名次、筹码都不变 */
    G.nev = 0;
    hm_drop_leavers(&G);
    CHECK(G.nev == 0 && G.seat[2].place == 1 && G.seat[2].stack > 0);
}

/* 机器人桌上真人都走了：这一手作废，下注退回，走的人垫底，其余按筹码排 */
static void abandon_mid_hand(void)
{
    new_game(4, 1000, 12);
    G.seat[1].stack = 1500;
    G.seat[2].stack = 400;
    G.seat[3].stack = 1100;
    hm_start_hand(&G);                 /* 庄 0，小盲 1，大盲 2，3 号先行动 */
    CHECK(hm_dealt(&G, 0) && hm_dealt(&G, 3) && !hm_dealt(&G, 4) && !hm_dealt(&G, -1));
    hm_act(&G, 3, HM_RAISE, 900);      /* 大半筹码在池里，也要按退回之后的算 */
    hm_leave(&G, 0);
    hm_abandon(&G);
    CHECK(!G.hand_active && hm_over(&G));
    CHECK_EQ(G.seat[0].place, 4);
    CHECK_EQ(G.seat[1].place, 1);
    CHECK_EQ(G.seat[2].place, 3);
    CHECK_EQ(G.seat[3].place, 2);
    CHECK_EQ(G.seat[3].stack, 1100);
    CHECK_EQ(hm_pot(&G), 0);
    CHECK_EQ(hm_total(&G), 4000);
    CHECK_EQ(hm_start_hand(&G), -1);

    new_game(2, 1000, 13);             /* 只剩真人和一个机器人：走的人第 2 名 */
    hm_start_hand(&G);
    hm_leave(&G, 0);
    hm_abandon(&G);
    CHECK(G.seat[0].place == 2 && G.seat[1].place == 1);
}

/* 随时叫停：名次永远是 1..n 各一个，走的人一定排在没走的后面，筹码守恒 */
static void abandon_anytime(void)
{
    struct rng r;
    rng_init_seed(&r, 99);
    for (int game = 0; game < 1500; game++) {
        int n = 2 + (int)rng_below(&r, HM_SEATS - 1), left[HM_SEATS] = { 0 };
        new_game(n, 300 + rng_below(&r, 2000), (uint64_t)game);
        uint32_t total = hm_total(&G);
        int steps = (int)rng_below(&r, 120);
        for (int k = 0; k < steps && !hm_over(&G); k++) {
            G.nev = 0;
            if (!G.hand_active) {
                hm_start_hand(&G);
                continue;
            }
            int act = 1 + (int)rng_below(&r, 6);          /* 分两句写：同一个调用里，参数先算哪个由编译器定 */
            uint32_t amt = rng_below(&r, 400);
            hm_act(&G, G.to_act, act, amt);
        }
        for (int i = 0; i < n; i++)
            if (G.seat[i].alive && G.seat[i].place == 0 && rng_below(&r, 2) == 0) {
                hm_leave(&G, i);
                left[i] = 1;
            }
        G.nev = 0;
        hm_abandon(&G);
        CHECK_EQ(hm_total(&G), total);
        CHECK(hm_over(&G));
        int seen[HM_SEATS + 1] = { 0 };
        for (int i = 0; i < n; i++)
            seen[G.seat[i].place <= n ? G.seat[i].place : 0]++;
        for (int p = 1; p <= n; p++)
            CHECK_EQ(seen[p], 1);
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++)
                if (left[i] && !left[j] && G.seat[j].alive)
                    CHECK(G.seat[i].place > G.seat[j].place);
    }
}

static void everyone_leaves(void)
{
    new_game(3, 1000, 10);
    hm_start_hand(&G);
    for (int i = 0; i < 3; i++)
        hm_leave(&G, i);
    while (G.hand_active)
        hm_auto(&G);
    CHECK(hm_over(&G));
    int seen[4] = { 0 };
    for (int i = 0; i < 3; i++) {
        CHECK(G.seat[i].place >= 1 && G.seat[i].place <= 3);
        seen[G.seat[i].place]++;
    }
    CHECK(seen[1] == 1 && seen[2] == 1 && seen[3] == 1);
}

static void prize_sums_to_pool(void)
{
    for (int n = 2; n <= HM_SEATS; n++) {
        uint32_t sum = 0;
        for (int p = 1; p <= n; p++)
            sum += hm_prize(n, p, 1001);
        CHECK_EQ(sum, 1001u * (uint32_t)n);
    }
}

/* 随机打 3000 场完整比赛：每一步都检查筹码守恒，最后名次必须是 1..n 各一个 */
static void fuzz_tournaments(void)
{
    struct rng r;
    rng_init_seed(&r, 20261124);
    long hands = 0, actions = 0, rejected = 0;
    for (int game = 0; game < 3000; game++) {
        int n = 2 + (int)rng_below(&r, HM_SEATS - 1);
        uint32_t stack = 100 + rng_below(&r, 3000);
        struct rng gr;
        rng_init_seed(&gr, (uint64_t)game * 7919 + 1);
        hm_init(&G, n, stack, 1 + (int)rng_below(&r, 8), &gr);
        uint32_t total = (uint32_t)n * stack;
        long guard = 0;
        while (!hm_over(&G)) {
            if (++guard > 200000) {
                CHECK(!"比赛没有结束");
                break;
            }
            if (!G.hand_active) {
                hands++;
                G.nev = 0;
                CHECK_EQ(hm_start_hand(&G), 0);
                CHECK_EQ(hm_total(&G), total);
                continue;
            }
            CHECK(G.to_act >= 0 && G.seat[G.to_act].in_hand && !G.seat[G.to_act].allin);
            struct hm_legal lg;
            hm_get_legal(&G, G.to_act, &lg);
            CHECK(lg.to_call <= G.seat[G.to_act].stack);
            CHECK(lg.min_to <= lg.max_to);
            G.nev = 0;
            int act = 1 + (int)rng_below(&r, 7);       /* 故意包含非法动作 */
            uint32_t span = lg.max_to - lg.min_to + 1;
            uint32_t amt = lg.min_to + rng_below(&r, span) + (rng_below(&r, 8) == 0 ? 1 : 0);
            if (rng_below(&r, 500) == 0)
                hm_leave(&G, (int)rng_below(&r, (uint32_t)n));
            int rc;
            if (G.seat[G.to_act].leaving) {
                hm_auto(&G);
                rc = HM_OK;
            } else {
                rc = hm_act(&G, G.to_act, act, amt);
            }
            if (rc == HM_OK)
                actions++;
            else
                rejected++;
            CHECK_EQ(hm_total(&G), total);
            CHECK(G.nev < HM_EVENTS);
            if (!G.hand_active) {      /* 摊牌：至少一人必须亮，而且都是赢了池的；没摊牌：谁都不用亮 */
                int must = 0;
                for (int i = 0; i < n; i++) {
                    must += G.seat[i].must_show;
                    if (G.seat[i].must_show)
                        CHECK(G.seat[i].in_hand && won(i) > 0);
                }
                CHECK(has_event(HM_EV_SHOWDOWN) ? must > 0 : must == 0);
            }
        }
        int seen[HM_SEATS + 1] = { 0 };
        for (int i = 0; i < n; i++) {
            CHECK(G.seat[i].place >= 1 && G.seat[i].place <= n);
            if (G.seat[i].place >= 1 && G.seat[i].place <= n)
                seen[G.seat[i].place]++;
        }
        for (int p = 1; p <= n; p++)
            CHECK_EQ(seen[p], 1);
    }
    printf("    （3000 场比赛，%ld 手牌，%ld 个动作，%ld 个非法动作被拒）\n", hands, actions, rejected);
}

/* 洗牌必须是一个排列；第一张牌在 52 种里大致均匀 */
static void shuffle_is_fair(void)
{
    struct rng r;
    rng_init_seed(&r, 42);
    int first[52] = { 0 };
    const int N = 52000;
    for (int k = 0; k < N; k++) {
        struct deck d;
        deck_shuffle(&d, &r);
        uint64_t mask = 0;
        for (int i = 0; i < 52; i++)
            mask |= 1ull << d.c[i];
        if (mask != (1ull << 52) - 1)
            CHECK(!"洗牌后不是 52 张不同的牌");
        first[d.c[0]]++;
    }
    double chi2 = 0;
    for (int i = 0; i < 52; i++) {
        double diff = first[i] - N / 52.0;
        chi2 += diff * diff / (N / 52.0);
    }
    CHECK(chi2 < 100);                 /* 自由度 51，99.99% 分位约 96 */

    struct rng os;
    rng_init_os(&os);
    struct deck a, b;
    deck_shuffle(&a, &os);
    deck_shuffle(&b, &os);
    CHECK(memcmp(a.c, b.c, 52) != 0);
}

int main(void)
{
    RUN(eval_exhaustive);
    RUN(eval_compare);
    RUN(pots_layers);
    RUN(heads_up_blinds);
    RUN(turn_order_and_errors);
    RUN(fold_out_returns_uncalled);
    RUN(short_allin_does_not_reopen);
    RUN(full_allin_reopens);
    RUN(three_way_side_pot);
    RUN(uncalled_bet_needs_no_show);
    RUN(uncontested_side_pot_needs_no_show);
    RUN(split_pot_odd_chip);
    RUN(short_blind_no_pointless_call);
    RUN(leavers_are_dropped);
    RUN(everyone_leaves);
    RUN(abandon_mid_hand);
    RUN(abandon_anytime);
    RUN(prize_sums_to_pool);
    RUN(shuffle_is_fair);
    RUN(fuzz_tournaments);
    return t_report();
}
