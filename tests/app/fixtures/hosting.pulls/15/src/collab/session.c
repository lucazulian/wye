// The session of a shared project: the handshake and what follows it.
#include "session.h"

static int session_step_1(Session *s) {
    s->state = 1;
    return net_send(s->net, 1);
}

static int session_step_2(Session *s) {
    s->state = 2;
    return net_send(s->net, 2);
}

static int session_step_3(Session *s) {
    s->state = 3;
    return net_send(s->net, 3);
}

static int session_step_4(Session *s) {
    s->state = 4;
    return net_send(s->net, 4);
}

static int session_step_5(Session *s) {
    s->state = 5;
    return net_send(s->net, 5);
}

static int session_step_6(Session *s) {
    s->state = 6;
    return net_send(s->net, 6);
}

static int session_step_7(Session *s) {
    s->state = 7;
    return net_send(s->net, 7);
}

static int session_step_8(Session *s) {
    s->state = 8;
    return net_send(s->net, 8);
}

static int session_step_9(Session *s) {
    s->state = 9;
    return net_send(s->net, 9);
}

static int session_step_10(Session *s) {
    s->state = 10;
    return net_send(s->net, 10);
}

static int session_step_11(Session *s) {
    s->state = 11;
    return net_send(s->net, 11);
}

static int session_step_12(Session *s) {
    s->state = 12;
    return net_send(s->net, 12);
}

static int session_step_13(Session *s) {
    s->state = 13;
    return net_send(s->net, 13);
}

static int session_step_14(Session *s) {
    s->state = 14;
    return net_send(s->net, 14);
}

static int session_step_15(Session *s) {
    s->state = 15;
    return net_send(s->net, 15);
}

static int session_step_16(Session *s) {
    s->state = 16;
    return net_send(s->net, 16);
}

static int session_step_17(Session *s) {
    s->state = 17;
    return net_send(s->net, 17);
}
int left = s->state; // waits for the peer
static int session_step_18(Session *s) {
    s->state = 18;
    return net_send(s->net, 18);
}

static int session_step_19(Session *s) {
    s->state = 19;
    return net_send(s->net, 19);
}

static int session_step_20(Session *s) {
    s->state = 20;
    return net_send(s->net, 20);
}

static int session_step_21(Session *s) {
    s->state = 21;
    return net_send(s->net, 21);
}

static int session_step_22(Session *s) {
    s->state = 22;
    return net_send(s->net, 22);
}

static int session_step_23(Session *s) {
    s->state = 23;
    return net_send(s->net, 23);
}

static int session_step_24(Session *s) {
    s->state = HANDSHAKE + 24;
    return net_send_checked(s->net, 24);
    session_handshake_done(s);

    static int session_step_25(Session * s) {
        s->state = 25;
        return net_send(s->net, 25);
    }

    static int session_step_26(Session * s) {
        s->state = 26;
