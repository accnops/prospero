// The sidebar's pinned sections: who is pinned where, in what order,
// and what holds still while the pointer is over the pane.

// The entries, one a line: T for "Your turn" or W for "Working", the
// session's key, and ~ when held where it no longer belongs.
static Str pinrows(Arena *a, Slice<PinSess> in, Slice<PinOut> out)
{
    Buf b(a, 256);
    for (iz i = 0; i < out.len; i++) {
        print(&b, out[i].pin==PIN_TURN ? Str("T ") : Str("W "));
        print(&b, (i64)in[out[i].sess].key);
        print(&b, out[i].held ? Str("~\n") : Str("\n"));
    }
    return finish(&b);
}

static PinSess pinsess(u64 key, i64 at)
{
    PinSess s = {};
    s.key  = key;
    s.root = 1;
    s.live = 1;
    s.at   = at;
    return s;
}

static void test_sidepins(Test *t)
{
    Arena a = t->perm;

    // Each reason, and none
    {
        Slice<PinSess> in = {};
        PinSess s;
        s = pinsess(1, 10);  in = push(&a, in, s);                            // quiet
        s = pinsess(2, 20);  s.unread = 1;          in = push(&a, in, s);     // turn
        s = pinsess(3, 30);  s.active = 1;          in = push(&a, in, s);     // work
        s = pinsess(4, 40);  s.jobs = 2;            in = push(&a, in, s);     // work
        s = pinsess(5, 50);  s.kidsbusy = 3;        in = push(&a, in, s);     // work
        s = pinsess(6, 5);   s.asks = 1;            in = push(&a, in, s);     // turn, first
        s = pinsess(7, 70);  s.kidasks = 1; s.active = 1; in = push(&a, in, s);  // turn
        s = pinsess(8, 80);  s.active = 1; s.unread = 1;  in = push(&a, in, s);  // work
        s = pinsess(9, 90);  s.unread = 1; s.root = 0;    in = push(&a, in, s);  // subagent
        s = pinsess(10, 99); s.asks = 1; s.live = 0;      in = push(&a, in, s);  // archived
        Slice<PinOut> out = sidepins(&a, in, {}, 0);
        expect(t, "pins.sections", pinrows(&a, in, out),
               "T 7\nT 6\nT 2\nW 8\nW 5\nW 4\nW 3\n");
    }

    // Held: a session read, and one that finished, stay where they were
    // while the pointer is there; a new one goes at its section's end
    {
        Slice<PinSess> in = {};
        PinSess s;
        s = pinsess(1, 10);  in = push(&a, in, s);                       // was turn, read now
        s = pinsess(2, 20);  s.unread = 1; in = push(&a, in, s);         // was work, done now
        s = pinsess(3, 30);  s.active = 1; in = push(&a, in, s);         // was work
        s = pinsess(4, 99);  s.unread = 1; in = push(&a, in, s);         // new, turn
        s = pinsess(5, 1);   s.active = 1; in = push(&a, in, s);         // was turn: asked
        PinHeld held[] = {{1, PIN_TURN}, {5, PIN_TURN}, {6, PIN_TURN}, {3, PIN_WORK}, {2, PIN_WORK}};
        Slice<PinHeld> h = {held, countof(held)};
        Slice<PinOut>  out = sidepins(&a, in, h, 1);
        expect(t, "pins.held", pinrows(&a, in, out), "T 1~\nT 5~\nT 4\nW 3\nW 2~\n");
        // Let go of: each where it belongs now
        out = sidepins(&a, in, h, 0);
        expect(t, "pins.unheld", pinrows(&a, in, out), "T 4\nT 2\nW 3\nW 5\n");
    }

    // A held session archived meanwhile goes at once
    {
        Slice<PinSess> in = {};
        PinSess s = pinsess(1, 10);
        s.unread = 1;
        s.live   = 0;
        in = push(&a, in, s);
        PinHeld held[] = {{1, PIN_TURN}};
        Slice<PinOut> out = sidepins(&a, in, {held, countof(held)}, 1);
        expect(t, "pins.held.gone", pinrows(&a, in, out), "");
    }
}
