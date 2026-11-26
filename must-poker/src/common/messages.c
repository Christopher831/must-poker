#include "common/messages.h"

#include <string.h>

/* 读完必须正好用光，且没有越界，才算合法。 */
static int done(const struct rbuf *r)
{
    return (r->err || r->pos != r->len) ? -1 : 0;
}

/* ---- 会话 ---- */

void enc_hello(struct wbuf *w, const struct m_hello *m)
{
    put_str(w, m->banner);
    put_str(w, m->server);
}
int dec_hello(struct rbuf *r, struct m_hello *m)
{
    get_str(r, m->banner, sizeof m->banner);
    get_str(r, m->server, sizeof m->server);
    return done(r);
}

void enc_login(struct wbuf *w, const struct m_login *m)
{
    put_str(w, m->name);
    put_u8(w, m->kind);
    if (m->secret_kind != SECRET_NONE) {
        put_u8(w, m->secret_kind);
        put_str(w, m->secret);
    }
}
int dec_login(struct rbuf *r, struct m_login *m)
{
    get_str(r, m->name, sizeof m->name);
    m->kind = get_u8(r);
    m->secret_kind = SECRET_NONE;
    m->secret[0] = '\0';
    if (!r->err && rb_left(r) > 0) {
        m->secret_kind = get_u8(r);
        get_str(r, m->secret, sizeof m->secret);
    }
    return done(r);
}

void enc_login_ok(struct wbuf *w, const struct m_login_ok *m)
{
    put_u32(w, m->player_id);
    put_u32(w, m->token);
    put_u32(w, m->chips);
    put_u16(w, m->udp_port);
    put_bytes(w, m->key, sizeof m->key);
}
int dec_login_ok(struct rbuf *r, struct m_login_ok *m)
{
    m->player_id = get_u32(r);
    m->token     = get_u32(r);
    m->chips     = get_u32(r);
    m->udp_port  = get_u16(r);
    get_bytes(r, m->key, sizeof m->key);
    return done(r);
}

void enc_error(struct wbuf *w, const struct m_error *m)
{
    put_u8(w, m->code);
    put_u32(w, m->ref_seq);
    put_str(w, m->text);
}
int dec_error(struct rbuf *r, struct m_error *m)
{
    m->code    = get_u8(r);
    m->ref_seq = get_u32(r);
    get_str(r, m->text, sizeof m->text);
    return done(r);
}

/* ---- 大厅 ---- */

void enc_table_list(struct wbuf *w, const struct m_table_list *m)
{
    put_u8(w, m->n);
    for (int i = 0; i < m->n; i++) {
        const struct m_table_entry *e = &m->t[i];
        put_u8(w, e->id);
        put_u8(w, e->state);
        put_u8(w, e->seated);
        put_u8(w, e->max_seats);
        put_u32(w, e->hand_no);
        put_u32(w, e->room);
        put_str(w, e->name);
        put_str(w, e->owner);
    }
}
int dec_table_list(struct rbuf *r, struct m_table_list *m)
{
    m->n = get_u8(r);
    if (m->n > TABLES_MAX)
        return -1;
    for (int i = 0; i < m->n; i++) {
        struct m_table_entry *e = &m->t[i];
        e->id        = get_u8(r);
        e->state     = get_u8(r);
        e->seated    = get_u8(r);
        e->max_seats = get_u8(r);
        e->hand_no   = get_u32(r);
        e->room      = get_u32(r);
        get_str(r, e->name, sizeof e->name);
        get_str(r, e->owner, sizeof e->owner);
    }
    return done(r);
}

void enc_create(struct wbuf *w, const struct m_create *m)
{
    put_str(w, m->name);
    put_u8(w, m->max_seats);
}
int dec_create(struct rbuf *r, struct m_create *m)
{
    get_str(r, m->name, sizeof m->name);
    m->max_seats = get_u8(r);
    return done(r);
}

void enc_join(struct wbuf *w, const struct m_join *m) { put_u8(w, m->table_id); }
int dec_join(struct rbuf *r, struct m_join *m)
{
    m->table_id = get_u8(r);
    return done(r);
}

void enc_join_room(struct wbuf *w, const struct m_join_room *m) { put_u32(w, m->room); }
int dec_join_room(struct rbuf *r, struct m_join_room *m)
{
    m->room = get_u32(r);
    return done(r);
}

void enc_presence(struct wbuf *w, const struct m_presence *m) { put_u8(w, m->here); }
int dec_presence(struct rbuf *r, struct m_presence *m)
{
    m->here = get_u8(r);
    return done(r);
}

void enc_table_state(struct wbuf *w, const struct m_table_state *m)
{
    put_u8(w, m->table_id);
    put_u8(w, m->state);
    put_u8(w, m->max_seats);
    put_u8(w, m->owner_seat);
    put_u16(w, m->udp_port);
    put_u16(w, m->live_port);
    put_u32(w, m->room);
    put_str(w, m->name);
    put_u8(w, m->nseats);
    for (int i = 0; i < m->nseats; i++) {
        const struct m_seat_info *s = &m->seat[i];
        put_u8(w, s->seat);
        put_u8(w, s->flags);
        put_u8(w, s->place);
        put_u32(w, s->player_id);
        put_u32(w, s->stack);
        put_str(w, s->name);
    }
}
int dec_table_state(struct rbuf *r, struct m_table_state *m)
{
    m->table_id   = get_u8(r);
    m->state      = get_u8(r);
    m->max_seats  = get_u8(r);
    m->owner_seat = get_u8(r);
    m->udp_port   = get_u16(r);
    m->live_port  = get_u16(r);
    m->room       = get_u32(r);
    get_str(r, m->name, sizeof m->name);
    m->nseats = get_u8(r);
    if (m->nseats > SEATS_MAX)
        return -1;
    for (int i = 0; i < m->nseats; i++) {
        struct m_seat_info *s = &m->seat[i];
        s->seat      = get_u8(r);
        s->flags     = get_u8(r);
        s->place     = get_u8(r);
        s->player_id = get_u32(r);
        s->stack     = get_u32(r);
        get_str(r, s->name, sizeof s->name);
        if (s->seat >= SEATS_MAX)
            return -1;
    }
    return done(r);
}

void enc_table_closed(struct wbuf *w, const struct m_table_closed *m)
{
    put_u8(w, m->table_id);
    put_u8(w, m->reason);
    put_str(w, m->text);
    put_u8(w, m->n);
    for (int i = 0; i < m->n; i++) {
        put_u8(w, m->e[i].place);
        put_u32(w, m->e[i].prize);
        put_str(w, m->e[i].name);
    }
}
int dec_table_closed(struct rbuf *r, struct m_table_closed *m)
{
    m->table_id = get_u8(r);
    m->reason   = get_u8(r);
    get_str(r, m->text, sizeof m->text);
    m->n = get_u8(r);
    if (m->n > SEATS_MAX)
        return -1;
    for (int i = 0; i < m->n; i++) {
        m->e[i].place = get_u8(r);
        m->e[i].prize = get_u32(r);
        get_str(r, m->e[i].name, sizeof m->e[i].name);
    }
    return done(r);
}

void enc_get_history(struct wbuf *w, const struct m_get_history *m) { put_u8(w, m->kind); }
int dec_get_history(struct rbuf *r, struct m_get_history *m)
{
    m->kind = get_u8(r);
    return done(r);
}

void enc_chat(struct wbuf *w, const struct m_chat *m)
{
    put_str(w, m->from);
    put_str(w, m->text);
}
int dec_chat(struct rbuf *r, struct m_chat *m)
{
    get_str(r, m->from, sizeof m->from);
    get_str(r, m->text, sizeof m->text);
    return done(r);
}

/* ---- 牌局 ---- */

void enc_hand_start(struct wbuf *w, const struct m_hand_start *m)
{
    put_u32(w, m->hand_no);
    put_u32(w, m->sb);
    put_u32(w, m->bb);
    put_u8(w, m->level);
    put_u8(w, m->button);
    put_u8(w, m->sb_seat);
    put_u8(w, m->bb_seat);
}
int dec_hand_start(struct rbuf *r, struct m_hand_start *m)
{
    m->hand_no = get_u32(r);
    m->sb      = get_u32(r);
    m->bb      = get_u32(r);
    m->level   = get_u8(r);
    m->button  = get_u8(r);
    m->sb_seat = get_u8(r);
    m->bb_seat = get_u8(r);
    return done(r);
}

void enc_hole(struct wbuf *w, const struct m_hole *m) { put_bytes(w, m->c, 2); }
int dec_hole(struct rbuf *r, struct m_hole *m)
{
    get_bytes(r, m->c, 2);
    return done(r);
}

void enc_turn(struct wbuf *w, const struct m_turn *m)
{
    put_u8(w, m->seat);
    put_u8(w, m->flags);
    put_u16(w, m->timeout_s);
    put_u32(w, m->to_call);
    put_u32(w, m->min_to);
    put_u32(w, m->max_to);
    put_u32(w, m->pot);
}
int dec_turn(struct rbuf *r, struct m_turn *m)
{
    m->seat      = get_u8(r);
    m->flags     = get_u8(r);
    m->timeout_s = get_u16(r);
    m->to_call   = get_u32(r);
    m->min_to    = get_u32(r);
    m->max_to    = get_u32(r);
    m->pot       = get_u32(r);
    return done(r);
}

void enc_action(struct wbuf *w, const struct m_action *m)
{
    put_u8(w, m->action);
    put_u32(w, m->amount);
}
int dec_action(struct rbuf *r, struct m_action *m)
{
    m->action = get_u8(r);
    m->amount = get_u32(r);
    return done(r);
}

void enc_player_action(struct wbuf *w, const struct m_player_action *m)
{
    put_u8(w, m->seat);
    put_u8(w, m->action);
    put_u8(w, m->is_auto);
    put_u32(w, m->amount);
    put_u32(w, m->street_bet);
    put_u32(w, m->stack);
    put_u32(w, m->pot);
}
int dec_player_action(struct rbuf *r, struct m_player_action *m)
{
    m->seat       = get_u8(r);
    m->action     = get_u8(r);
    m->is_auto    = get_u8(r);
    m->amount     = get_u32(r);
    m->street_bet = get_u32(r);
    m->stack      = get_u32(r);
    m->pot        = get_u32(r);
    return done(r);
}

void enc_board(struct wbuf *w, const struct m_board *m)
{
    put_u8(w, m->street);
    put_u8(w, m->n);
    put_bytes(w, m->c, m->n);
}
int dec_board(struct rbuf *r, struct m_board *m)
{
    memset(m, 0xFF, sizeof *m);
    m->street = get_u8(r);
    m->n      = get_u8(r);
    if (m->n > 5)
        return -1;
    get_bytes(r, m->c, m->n);
    return done(r);
}

void enc_showdown(struct wbuf *w, const struct m_showdown *m)
{
    put_u8(w, m->n);
    for (int i = 0; i < m->n; i++) {
        put_u8(w, m->e[i].seat);
        put_bytes(w, m->e[i].c, 2);
        put_str(w, m->e[i].hand);
    }
}
int dec_showdown(struct rbuf *r, struct m_showdown *m)
{
    m->n = get_u8(r);
    if (m->n > SEATS_MAX)
        return -1;
    for (int i = 0; i < m->n; i++) {
        m->e[i].seat = get_u8(r);
        get_bytes(r, m->e[i].c, 2);
        get_str(r, m->e[i].hand, sizeof m->e[i].hand);
    }
    return done(r);
}

void enc_pot(struct wbuf *w, const struct m_pot *m)
{
    put_u8(w, m->kind);
    put_u8(w, m->index);
    put_u8(w, m->seat);
    put_u32(w, m->amount);
}
int dec_pot(struct rbuf *r, struct m_pot *m)
{
    m->kind   = get_u8(r);
    m->index  = get_u8(r);
    m->seat   = get_u8(r);
    m->amount = get_u32(r);
    return done(r);
}

void enc_hand_end(struct wbuf *w, const struct m_hand_end *m)
{
    put_u32(w, m->hand_no);
    put_u32(w, m->pause_ms);
    put_u8(w, m->can_show);
    put_u8(w, m->over);
}
int dec_hand_end(struct rbuf *r, struct m_hand_end *m)
{
    m->hand_no  = get_u32(r);
    m->pause_ms = get_u32(r);
    m->can_show = get_u8(r);
    m->over     = get_u8(r);
    return done(r);
}

void enc_show(struct wbuf *w, const struct m_show *m) { put_u8(w, m->show); }
int dec_show(struct rbuf *r, struct m_show *m)
{
    m->show = get_u8(r);
    return done(r);
}

void enc_show_cards(struct wbuf *w, const struct m_show_cards *m)
{
    put_u8(w, m->seat);
    put_bytes(w, m->c, 2);
    put_str(w, m->hand);
}
int dec_show_cards(struct rbuf *r, struct m_show_cards *m)
{
    m->seat = get_u8(r);
    get_bytes(r, m->c, 2);
    get_str(r, m->hand, sizeof m->hand);
    return done(r);
}

/* ---- UDP ---- */

void enc_discover(struct wbuf *w, const struct m_discover *m) { put_u32(w, m->nonce); }
int dec_discover(struct rbuf *r, struct m_discover *m)
{
    m->nonce = get_u32(r);
    return done(r);
}

void enc_offer(struct wbuf *w, const struct m_offer *m)
{
    put_u32(w, m->nonce);
    put_u16(w, m->tcp_port);
    put_u8(w, m->players);
    put_u8(w, m->tables);
    put_str(w, m->server);
}
int dec_offer(struct rbuf *r, struct m_offer *m)
{
    m->nonce    = get_u32(r);
    m->tcp_port = get_u16(r);
    m->players  = get_u8(r);
    m->tables   = get_u8(r);
    get_str(r, m->server, sizeof m->server);
    return done(r);
}

void enc_ping(struct wbuf *w, const struct m_ping *m)
{
    put_u32(w, m->player_id);
    put_u32(w, m->token);
    put_u32(w, m->t_ms);
}
int dec_ping(struct rbuf *r, struct m_ping *m)
{
    m->player_id = get_u32(r);
    m->token     = get_u32(r);
    m->t_ms      = get_u32(r);
    return done(r);
}

void enc_snapshot(struct wbuf *w, const struct m_snapshot *m)
{
    put_u32(w, m->epoch);
    put_u8(w, m->table_id);
    put_u16(w, m->udp_port);
    put_u32(w, m->hand_no);
    put_u32(w, m->pot);
    put_u32(w, m->sb);
    put_u32(w, m->bb);
    put_u8(w, m->street);
    put_u8(w, m->button);
    put_u8(w, m->to_act);
    put_u8(w, m->shown);
    put_u8(w, m->nboard);
    put_bytes(w, m->board, m->nboard);
    put_u8(w, m->nseats);
    for (int i = 0; i < m->nseats; i++) {
        const struct m_snap_seat *s = &m->seat[i];
        put_u8(w, s->seat);
        put_u8(w, s->flags);
        put_bytes(w, s->c, 2);
        put_u32(w, s->stack);
        put_u32(w, s->street_bet);
        put_str(w, s->name);
    }
    put_u32(w, m->room);
    put_str(w, m->name);
    put_str(w, m->last);
    put_u16(w, m->server_port);
}
int dec_snapshot(struct rbuf *r, struct m_snapshot *m)
{
    memset(m->board, 0xFF, sizeof m->board);
    m->epoch    = get_u32(r);
    m->table_id = get_u8(r);
    m->udp_port = get_u16(r);
    m->hand_no  = get_u32(r);
    m->pot      = get_u32(r);
    m->sb       = get_u32(r);
    m->bb       = get_u32(r);
    m->street   = get_u8(r);
    m->button   = get_u8(r);
    m->to_act   = get_u8(r);
    m->shown    = get_u8(r);
    m->nboard   = get_u8(r);
    if (m->nboard > 5)
        return -1;
    get_bytes(r, m->board, m->nboard);
    m->nseats = get_u8(r);
    if (m->nseats > SEATS_MAX)
        return -1;
    for (int i = 0; i < m->nseats; i++) {
        struct m_snap_seat *s = &m->seat[i];
        s->seat       = get_u8(r);
        s->flags      = get_u8(r);
        get_bytes(r, s->c, 2);
        s->stack      = get_u32(r);
        s->street_bet = get_u32(r);
        get_str(r, s->name, sizeof s->name);
    }
    m->room = get_u32(r);
    get_str(r, m->name, sizeof m->name);
    get_str(r, m->last, sizeof m->last);
    m->server_port = get_u16(r);
    return done(r);
}

void enc_ticker(struct wbuf *w, const struct m_ticker *m)
{
    put_str(w, m->text);
    put_u16(w, m->server_port);
}
int dec_ticker(struct rbuf *r, struct m_ticker *m)
{
    get_str(r, m->text, sizeof m->text);
    m->server_port = get_u16(r);
    return done(r);
}

void enc_danmaku(struct wbuf *w, const struct m_danmaku *m)
{
    put_str(w, m->from);
    put_str(w, m->text);
}
int dec_danmaku(struct rbuf *r, struct m_danmaku *m)
{
    get_str(r, m->from, sizeof m->from);
    get_str(r, m->text, sizeof m->text);
    return done(r);
}

void enc_status(struct wbuf *w, const struct m_status *m)
{
    put_u8(w, m->table_id);
    put_u8(w, m->alive);
    put_u32(w, m->pid);
    put_u32(w, m->hand_no);
    put_u32(w, m->bb);
    put_u32(w, m->dropped);
}
int dec_status(struct rbuf *r, struct m_status *m)
{
    m->table_id = get_u8(r);
    m->alive    = get_u8(r);
    m->pid      = get_u32(r);
    m->hand_no  = get_u32(r);
    m->bb       = get_u32(r);
    m->dropped  = get_u32(r);
    return done(r);
}
