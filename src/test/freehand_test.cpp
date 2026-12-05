// Freehand tests: the prompt, context.json written and read back, edits
// taken and refused, calls paired again, the log's references, the
// meter, and the meter's place outside the prompt cache

static Msg fhtestmsg(Arena *a, i32 role, i64 seq, Str text, Str call)
{
    Msg m = {};
    m.role = role;
    m.seq  = seq;
    if (role == ROLE_ASSISTANT) {
        if (text.len) {
            Block b = {};
            b.type = BLOCK_TEXT;
            b.text = text;
            m.blocks = push(a, m.blocks, b);
        }
        if (call.len) {
            Block b = {};
            b.type = BLOCK_CALL;
            b.id   = call;
            b.name = "shell";
            b.args = "{\"command\":\"ls\"}";
            m.blocks = push(a, m.blocks, b);
        }
    } else {
        m.text   = text;
        m.callid = call;
    }
    return m;
}

// The messages' roles and texts in one line, for comparison
static Str fhshow(Arena *a, Slice<Msg> h)
{
    Buf b(a, 256);
    for (iz i = 0; i < h.len; i++) {
        Msg *m = &h[i];
        print(&b, i ? Str(" | ") : Str(""));
        print(&b, fhrolename(m->role));
        print(&b, ":");
        if (m->role == ROLE_ASSISTANT) {
            for (iz k = 0; k < m->blocks.len; k++) {
                print(&b, k ? Str(",") : Str(""));
                print(&b, blockname(m->blocks[k].type));
                if (m->blocks[k].type == BLOCK_CALL) {
                    print(&b, "=");
                    print(&b, m->blocks[k].id);
                }
            }
        } else {
            if (m->role == ROLE_TOOL) {
                print(&b, m->callid);
                print(&b, "=");
            }
            print(&b, m->text);
        }
    }
    return finish(&b);
}

static void test_freehand(Test *t)
{
    Arena *a   = &t->perm;
    Arena  tmp = *a;  // scratch, apart from what a holds
    tmp.beg += (tmp.end - tmp.beg)/2;

    // The prompt: the tools offered, the file, and where it works
    {
        ToolEnv te = {};
        te.deny = ~((u32)1 << TOOL_SHELL);
        Str p = fhprompt(a, "/st/sessions/x/context.json", &te, "/w", 0);
        expect(t, "fh prompt tools", istr(a, find(p, "Tools: shell.\n") >= 0), "1");
        expect(t, "fh prompt file", istr(a, find(p, "is the file /st/sessions/x/context.json,") >= 0), "1");
        expect(t, "fh prompt cwd", istr(a, find(p, "\nWorking directory: /w\n") >= 0), "1");
        expect(t, "fh prompt no rules", istr(a, find(p, "Guidelines") < 0), "1");
    }

    Slice<Msg> h = {};
    h = push(a, h, fhtestmsg(a, ROLE_USER, 3, "fix it", {}));
    h = push(a, h, fhtestmsg(a, ROLE_ASSISTANT, 5, "looking", "c1"));
    h = push(a, h, fhtestmsg(a, ROLE_TOOL, 6, "a\nb", "c1"));
    h = push(a, h, fhtestmsg(a, ROLE_ASSISTANT, 7, {}, "c2"));
    h = push(a, h, fhtestmsg(a, ROLE_TOOL, 8, "big output", "c2"));
    {
        Block th = {};
        th.type = BLOCK_THINK;
        th.text = "hmm";
        th.sig  = "SIG";
        Slice<Block> bl = {};
        bl = push(a, bl, th);
        for (iz i = 0; i < h[3].blocks.len; i++) {
            bl = push(a, bl, h[3].blocks[i]);
        }
        h[3].blocks = bl;
    }

    // Written one message to a line, without signatures
    Str file = fhcontext(a, h);
    expect(t, "fh file", file,
           "{\"messages\": [\n"
           "{\"seq\":3,\"role\":\"user\",\"text\":\"fix it\"},\n"
           "{\"seq\":5,\"role\":\"assistant\",\"blocks\":[{\"type\":\"text\",\"text\":\"looking\"},"
           "{\"type\":\"call\",\"id\":\"c1\",\"name\":\"shell\",\"args\":\"{\\\"command\\\":\\\"ls\\\"}\"}]},\n"
           "{\"seq\":6,\"role\":\"tool\",\"call\":\"c1\",\"text\":\"a\\nb\"},\n"
           "{\"seq\":7,\"role\":\"assistant\",\"blocks\":[{\"type\":\"think\",\"text\":\"hmm\"},"
           "{\"type\":\"call\",\"id\":\"c2\",\"name\":\"shell\",\"args\":\"{\\\"command\\\":\\\"ls\\\"}\"}]},\n"
           "{\"seq\":8,\"role\":\"tool\",\"call\":\"c2\",\"text\":\"big output\"}\n"
           "]}\n");

    // Read back as it was: the very messages, signatures and all
    {
        FhLoad r = fhloadtext(a, tmp, file, h, {});
        expect(t, "fh same err", r.err, "");
        b32 same = r.msgs.len == h.len;
        for (iz i = 0; same && i < h.len; i++) {
            same = fhsame(&r.msgs[i], &h[i]);
        }
        expect(t, "fh same", istr(a, same), "1");
        expect(t, "fh same sig", r.msgs[3].blocks[0].sig, "SIG");
        expect(t, "fh same counts", istr(a, r.repaired*10 + r.dropped), "0");
    }

    // An edit: the first exchange gone, a result shortened, with the
    // step's response and results (the tail) after it
    Str edited =
        "{\"messages\": [\n"
        "{\"seq\":3,\"role\":\"user\",\"text\":\"fix it\"},\n"
        "{\"seq\":7},\n"
        "{\"seq\":8,\"role\":\"tool\",\"call\":\"c2\",\"text\":\"[elided]\"}\n"
        "]}\n";
    Slice<Msg> tail = {};
    tail = push(a, tail, fhtestmsg(a, ROLE_ASSISTANT, 9, {}, "c3"));
    tail = push(a, tail, fhtestmsg(a, ROLE_TOOL, 10, "ok", "c3"));
    FhLoad ed = fhloadtext(a, tmp, edited, h, tail);
    expect(t, "fh edit err", ed.err, "");
    expect(t, "fh edit", fhshow(a, ed.msgs),
           "user:fix it | assistant:think,call=c2 | tool:c2=[elided] | "
           "assistant:call=c3 | tool:c3=ok");
    expect(t, "fh edit keeps sig", ed.msgs[1].blocks[0].sig, "SIG");
    expect(t, "fh edit keeps seq", istr(a, ed.msgs[2].seq), "8");

    // Its record: what stayed as it was, a reference; replayed alike
    {
        Slice<Msg> all = h;
        all.cap = all.len;
        for (iz i = 0; i < tail.len; i++) {
            all = push(a, all, tail[i]);
        }
        Buf     b(a, 1024);
        JsonOut w = {&b};
        putobject(&w);
        fhputlog(&w, ed.msgs, all);
        putend(&w);
        Str log = finish(&b);
        expect(t, "fh log", log,
               "{\"messages\":[{\"seq\":3},{\"seq\":7},"
               "{\"seq\":8,\"role\":\"tool\",\"call\":\"c2\",\"text\":\"[elided]\"},"
               "{\"seq\":9},{\"seq\":10}]}");
        JsonDoc d  = jsonparse(&tmp, log);
        FhLoad  re = fhload(a, jsonget(d.root, "messages"), all, {});
        b32 same = re.msgs.len == ed.msgs.len;
        for (iz i = 0; same && i < re.msgs.len; i++) {
            same = fhsame(&re.msgs[i], &ed.msgs[i]);
        }
        expect(t, "fh replay", istr(a, same && !re.err.len), "1");
    }

    // Calls paired again: a result without its call dropped, a call
    // without its result given one; reasoning rewritten left out; a
    // conversation that no longer begins with the user given a start
    {
        Str s =
            "{\"messages\": [\n"
            "{\"seq\":6,\"role\":\"tool\",\"call\":\"c1\",\"text\":\"a\\nb\"},\n"
            "{\"seq\":7,\"role\":\"assistant\",\"blocks\":[{\"type\":\"think\",\"text\":\"rewritten\"},"
            "{\"type\":\"call\",\"id\":\"c2\",\"name\":\"shell\",\"args\":\"{}\"}]},\n"
            "{\"role\":\"user\",\"text\":\"a note to self\"}\n"
            "]}";
        FhLoad r = fhloadtext(a, tmp, s, h, {});
        expect(t, "fh pair err", r.err, "");
        expect(t, "fh pair", fhshow(a, r.msgs),
               "user:(The start of the conversation was taken out of the context.) | "
               "assistant:call=c2 | "
               "tool:c2=(This call's result was taken out of the context.) | "
               "user:a note to self");
        expect(t, "fh pair counts", istr(a, r.repaired*10 + r.dropped), "21");
        expect(t, "fh new seq", istr(a, r.msgs[3].seq), "0");
    }

    // Refused: not JSON, a role unknown, a result with no call, a block
    // of no type known
    {
        FhLoad r = fhloadtext(a, tmp, "{\"messages\": [", h, {});
        expect(t, "fh bad json", istr(a, startswith(r.err, "it is not valid JSON")), "1");
        r = fhloadtext(a, tmp, "{\"messages\":[{\"role\":\"system\",\"text\":\"x\"}]}", h, {});
        expect(t, "fh bad role", r.err, "message 1: role must be user, assistant or tool");
        r = fhloadtext(a, tmp, "{\"messages\":[{\"role\":\"user\",\"text\":\"x\"},"
                               "{\"role\":\"tool\",\"text\":\"y\"}]}", h, {});
        expect(t, "fh bad result", r.err, "message 2: a tool result needs the call it answers");
        r = fhloadtext(a, tmp, "{\"messages\":[{\"role\":\"assistant\",\"blocks\":"
                               "[{\"type\":\"image\"}]}]}", h, {});
        expect(t, "fh bad block", r.err,
               "message 1: a block's type must be text, call, think or redacted");
        r = fhloadtext(a, tmp, "{\"messages\":[{\"seq\":99}]}", h, {});
        expect(t, "fh bad ref", r.err, "message 1 has no role, and no seq of a message there was");
        r = fhloadtext(a, tmp, "{\"msgs\":[]}", h, {});
        expect(t, "fh no array", r.err, "it must be {\"messages\": [...]}");
        r = fhloadtext(a, tmp, "[{\"seq\":3}]", h, {});
        expect(t, "fh bare array", fhshow(a, r.msgs), "user:fix it");
    }

    // The meter
    {
        FhMeter m = {};
        m.step     = 7;
        m.context  = 41302;
        m.window   = 200000;
        m.in       = 1234567;
        m.cached   = 1000000;
        m.out      = 6012;
        m.microusd = 1234567;
        m.ms       = 270000;
        expect(t, "fh meter", fhmeter(a, &m),
               "[meter] step 7 | context 41,302 / 200,000 tokens | in 1,234,567 "
               "(cached 1,000,000) out 6,012 | $1.23 | 4.5 min this turn");
        m.window   = 0;
        m.microusd = 0;
        m.unpriced = 2;
        m.note     = "Your edit of context.json was loaded.";
        expect(t, "fh meter unpriced", fhmeter(a, &m),
               "[harness] Your edit of context.json was loaded.\n"
               "[meter] step 7 | context 41,302 tokens | in 1,234,567 "
               "(cached 1,000,000) out 6,012 | cost unknown | 4.5 min this turn");
        m.microusd = 50000;
        m.note     = {};
        expect(t, "fh meter some unpriced", istr(a, find(fhmeter(a, &m),
               "| $0.05 (some requests unpriced) |") >= 0), "1");
    }

    // The meter, transient, holds no cache breakpoint: the last message's
    // goes on the result before it, where the next request reads it
    {
        ModelConf mc = {};
        mc.name = "m";
        Slice<Msg> q = {};
        q = push(a, q, fhtestmsg(a, ROLE_USER, 1, "go", {}));
        q = push(a, q, fhtestmsg(a, ROLE_ASSISTANT, 2, {}, "c1"));
        q = push(a, q, fhtestmsg(a, ROLE_TOOL, 3, "done", "c1"));
        Msg meter = {};
        meter.role      = ROLE_USER;
        meter.text      = "[meter] step 2";
        meter.transient = 1;
        q = push(a, q, meter);
        ChatReq r = {};
        r.mc      = &mc;
        r.tools   = "[]";
        r.history = q;
        Str body = anencode(a, tmp, &r);
        expect(t, "fh meter uncached", istr(a,
               find(body, "\"content\":\"done\",\"cache_control\":{\"type\":\"ephemeral\"}}") >= 0),
               "1");
        expect(t, "fh meter after", istr(a,
               find(body, "{\"type\":\"text\",\"text\":\"[meter] step 2\"}]") >= 0), "1");
    }
}
