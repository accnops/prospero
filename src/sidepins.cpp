// Sessions sidebar: the sections pinned above the tree
//
// "Your turn" lists the sessions waiting for the user: one asking (or
// with a subagent asking), and one idle with activity since it was last
// shown (unread). "Working" lists those at work: running a turn, or
// between turns with background jobs, or with subagents at work. Only
// roots are pinned (a subagent's work shows on its root's entry), none
// archived, in the Trash or read-only. Each one is in the tree below as
// well, where it is in its group, folder and host: a pinned entry is a
// shortcut to it.
//
// An ask comes before everything (the turn cannot go on without the
// user), so a session asking while at work is the user's turn; one at
// work otherwise is working, unread or not. Within a section, asks come
// first, then by at (the sidebar's sorting time), most recent first,
// ties as given.
//
// While the GUI holds its rows still (the pointer over the pane), the
// entries it last showed (held) keep their sections and order, even
// those no longer pinned, so that nothing moves from under a click: a
// session read or finished there leaves once the pointer does. A newly
// pinned one goes at the end of its section.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    PIN_NONE,
    PIN_TURN,   // "Your turn"
    PIN_WORK,   // "Working"
};

enum : i32 {
    PIN_HELDMAX = 64,  // entries whose places the GUI holds (sidepins)
};

// A session as the pinned sections see it.
struct PinSess {
    u64  key;       // stable across frames: its host and sid, hashed
    b32  root;      // no parent: a session of its own, or a side chat
    b32  live;      // listed, not archived, in the Trash or read-only
    b32  unread;    // activity since it was last shown (sessunread)
    b32  asks;      // waits for an answer
    b32  kidasks;   // a subagent under it does
    b32  active;    // runs a turn
    i64  jobs;      // background jobs running
    i32  kidsbusy;  // subagents under it running a turn or jobs
    i64  at;        // its sorting time, most recent first
};

// An entry as the GUI showed it.
struct PinHeld {
    u64 key;
    i32 pin;  // PIN_*
};

// An entry to show: its session (an index into the input) and section.
struct PinOut {
    i32 sess;
    i32 pin;
    b32 held;  // shown where it was, though no longer pinned there
};

// The section a session belongs in, if any.
static i32 pinof(PinSess *s)
{
    if (!s->root || !s->live) {
        return PIN_NONE;
    } else if (s->asks || s->kidasks) {
        return PIN_TURN;
    } else if (s->active || s->jobs>0 || s->kidsbusy>0) {
        return PIN_WORK;
    }
    return s->unread ? PIN_TURN : PIN_NONE;
}

struct PinSort {
    i32  sess;
    i32  pin;
    b32  ask;
    i64  at;
    iz   order;  // as given, for ties
};

static b32 pinbefore(PinSort *a, PinSort *b)
{
    if (a->pin != b->pin) {
        return a->pin < b->pin;
    } else if (a->ask != b->ask) {
        return a->ask;
    } else if (a->at != b->at) {
        return a->at > b->at;
    }
    return a->order < b->order;
}

// The entries to show, "Your turn" first, then "Working". With hold,
// held's entries keep their sections and order while their sessions are
// still roots to show, then new ones follow, each at its section's end.
static Slice<PinOut> sidepins(Arena *a, Slice<PinSess> in, Slice<PinHeld> held, b32 hold)
{
    Slice<PinSort> fresh = {};
    for (iz i = 0; i < in.len; i++) {
        i32 pin = pinof(&in[i]);
        if (pin != PIN_NONE) {
            PinSort e = {(i32)i, pin, in[i].asks || in[i].kidasks, in[i].at, i};
            fresh = push(a, fresh, e);
        }
    }
    sort(fresh.data, fresh.len, pinbefore, *a);

    Slice<PinOut> out = {};
    if (!hold) {
        for (iz i = 0; i < fresh.len; i++) {
            out = push(a, out, PinOut{fresh[i].sess, fresh[i].pin, 0});
        }
        return out;
    }

    // Each held entry's session, if still a root to show, and so taken:
    // held first, where they were, then the rest of each section
    i32 *at    = alloc<i32>(a, held.len);
    b32 *taken = alloc<b32>(a, in.len);
    for (iz h = 0; h < held.len; h++) {
        at[h] = -1;
        for (iz i = 0; i < in.len; i++) {
            if (!taken[i] && in[i].key==held[h].key && in[i].root && in[i].live) {
                taken[i] = 1;
                at[h]    = (i32)i;
                break;
            }
        }
    }
    for (i32 pin = PIN_TURN; pin <= PIN_WORK; pin++) {
        for (iz h = 0; h < held.len; h++) {
            if (held[h].pin==pin && at[h]>=0) {
                out = push(a, out, PinOut{at[h], pin, pinof(&in[at[h]])!=pin});
            }
        }
        for (iz i = 0; i < fresh.len; i++) {
            if (fresh[i].pin==pin && !taken[fresh[i].sess]) {
                taken[fresh[i].sess] = 1;
                out = push(a, out, PinOut{fresh[i].sess, pin, 0});
            }
        }
    }
    return out;
}
