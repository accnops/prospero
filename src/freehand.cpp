// Freehand: a session that leaves the decisions to the model
//
// A role with freehand = yes (the built-in role freehand is one) runs its
// sessions the way Microsoft's Freehand harness does, after its paper's
// finding that frontier models do best with the least decided for them
// (github.com/microsoft/FreeHand, MIT; the ideas, not its code or text):
//
// - A short, purely descriptive system prompt (fhprompt) in place of
//   Prospero's own: no rules, no workflow, only what the harness is.
//   The instructions files still follow it, as the user's wishes.
// - The role's tools only, by default the shell alone, whose commands
//   set their own timeouts and move to the background past them.
// - A context the model edits itself: before each request the engine
//   writes the conversation to context.json in the session's directory
//   (fhcontext), one message to a line, and before the next it reads the
//   file back. If the model changed it, its version is the conversation
//   from then on (fhload), with what came since the file was written
//   (the step's response and its results) after it. A file that does
//   not parse is not taken, and the model is told why.
// - No compaction at a threshold: the context is the model's to keep.
//   One the server rejects as too long is still compacted, as the last
//   resort it is in other sessions, and /compact still works.
// - A meter (fhmeter) at the end of each request: the step, the
//   context's size, the session's tokens and cost, and the turn's time.
//   It is not kept in the conversation, so only the latest one is seen.
//
// An adopted edit is logged (EV_COMPACT, kind "context") with the whole
// conversation it left, each message unchanged as a reference to its
// record ({"seq":N}), so that a replay rebuilds it alike.
//
// This is free and unencumbered software released into the public domain.

enum : i32 {
    FH_MAXFILE = 64 << 20,  // bytes of context.json read back, at most
};

// The system prompt of a freehand session: what the harness is, where its
// context is kept, and where it works.
static Str fhprompt(Arena *a, Str path, ToolEnv *te, Str cwd, b32 nofolder)
{
    Buf b(a, 2048);
    print(&b,
        "You are a coding agent in a minimal harness: a loop that sends you "
        "this conversation, runs the tools you call, and adds their "
        "results. Nothing else is decided for you. How you approach the "
        "task, and how you use your context, are yours to manage. Complete "
        "the task as efficiently and accurately as you can.\n\n");
    print(&b, "Tools:");
    b32 any = 0;
    for (i32 t = 0; t < TOOL_COUNT; t++) {
        if (tooloffered(te, t)) {
            print(&b, any ? Str(", ") : Str(" "));
            print(&b, toolnames[t]);
            any = 1;
        }
    }
    print(&b, any ? Str(".\n\n") : Str(" none.\n\n"));
    print(&b, "Your context, the conversation after this prompt, is the file ");
    print(&b, path);
    print(&b,
        ", written before each of your requests. You may edit it to remove, "
        "shorten or reorganize anything: if it changed, your version is what "
        "is sent next. Each line of its messages array is one message, a "
        "JSON object; a tool result must follow the assistant message whose "
        "call it answers. Taking out what no longer matters keeps you "
        "focused and saves tokens.\n\n"
        "At the end of each request, a [meter] line gives the step, the "
        "context's size, the tokens and cost so far, and the time this turn "
        "has taken. It is not kept in the context.\n\n"
        "When the task is done, reply without calling a tool: that reply "
        "ends the turn, so say what you produced and where.\n");
    print(&b, "\nWorking directory: ");
    print(&b, cwd);
    if (nofolder) {
        print(&b, " (a private folder for this session; there is no project)");
    }
    print(&b, "\nPlatform: ");
    print(&b, te->windows ? Str("Windows") : Str("POSIX (macOS or Linux)"));
    print(&b, "\n");
    return finish(&b);
}

static Str fhrolename(i32 role)
{
    return role==ROLE_USER ? Str("user") : role==ROLE_TOOL ? Str("tool") : Str("assistant");
}

// One message as context.json has it, or as a reference to its record
// alone (ref), as the log keeps one the edit left as it was.
static void fhputmsg(JsonOut *w, Msg *m, b32 ref)
{
    putobject(w);
    if (m->seq > 0) {
        putintkey(w, "seq", m->seq);
    }
    if (ref && m->seq>0) {
        putend(w);
        return;
    }
    putstrkey(w, "role", fhrolename(m->role));
    switch (m->role) {
    case ROLE_USER:
        putstrkey(w, "text", m->text);
        if (m->images.len) {
            putkey(w, "images");
            putarray(w);
            for (iz i = 0; i < m->images.len; i++) {
                putstr(w, m->images[i].name);
            }
            putend(w);
        }
        if (m->files.len) {
            putkey(w, "files");
            putarray(w);
            for (iz i = 0; i < m->files.len; i++) {
                putstr(w, m->files[i].name);
            }
            putend(w);
        }
        break;
    case ROLE_TOOL:
        putstrkey(w, "call", m->callid);
        putstrkey(w, "text", m->text);
        if (m->error) {
            putkey(w, "error");
            putbool(w, 1);
        }
        if (m->image.len) {
            putstrkey(w, "image", m->image);
        }
        break;
    case ROLE_ASSISTANT:
        putkey(w, "blocks");
        putarray(w);
        for (iz i = 0; i < m->blocks.len; i++) {
            Block *k = &m->blocks[i];
            putobject(w);
            putstrkey(w, "type", blockname(k->type));
            if (k->type == BLOCK_CALL) {
                putstrkey(w, "id", k->id);
                putstrkey(w, "name", k->name);
                putstrkey(w, "args", k->args);
            } else if (k->type != BLOCK_REDACTED) {
                putstrkey(w, "text", k->text);
            }
            putend(w);
        }
        putend(w);
        break;
    }
    putend(w);
}

// The conversation as context.json: valid JSON with one message to a
// line, for the model to edit with line tools as well as JSON ones.
static Str fhcontext(Arena *a, Slice<Msg> h)
{
    Buf b(a, 4096);
    print(&b, "{\"messages\": [\n");
    for (iz i = 0; i < h.len; i++) {
        JsonOut w = {&b};
        fhputmsg(&w, &h[i], 0);
        print(&b, i+1<h.len ? Str(",\n") : Str("\n"));
    }
    print(&b, "]}\n");
    return finish(&b);
}

// Whether two messages say the same to the model, as context.json shows
// them.
static b32 fhsame(Msg *x, Msg *y)
{
    if (x->role!=y->role || x->seq!=y->seq || !(x->text==y->text) ||
            !(x->callid==y->callid) || x->error!=y->error ||
            !(x->image==y->image) || x->images.len!=y->images.len ||
            x->files.len!=y->files.len || x->blocks.len!=y->blocks.len) {
        return 0;
    }
    for (iz i = 0; i < x->blocks.len; i++) {
        Block *p = &x->blocks[i];
        Block *q = &y->blocks[i];
        if (p->type!=q->type || !(p->text==q->text) || !(p->sig==q->sig) ||
                !(p->id==q->id) || !(p->name==q->name) || !(p->args==q->args)) {
            return 0;
        }
    }
    return 1;
}

// The message of the old conversation with a record's seq, or null. The
// seqs grow along the conversation, so the search goes on from where the
// last one ended (*hint).
static Msg *fhfind(Slice<Msg> old, i64 seq, iz *hint)
{
    if (seq <= 0) {
        return 0;
    }
    for (iz n = 0; n < old.len; n++) {
        iz i = (*hint + n) % old.len;
        if (old[i].seq == seq) {
            *hint = i + 1;
            return &old[i];
        }
    }
    return 0;
}

struct FhLoad {
    Slice<Msg> msgs;
    Str        err;       // why the edit was not taken, null if it was
    i32        repaired;  // results dropped or added to pair the calls
    i32        dropped;   // reasoning left out, which only the model's
                          // own server can sign
};

// A message of the edit, in perm, as ix'th of the array: the old one
// with its seq where the edit left it as it was, else one made of what
// the edit says, keeping from the old one what the file does not show
// (signatures, images, the spill).
static Str fhmsg(Arena *perm, Json *x, iz ix, Slice<Msg> old, iz *hint,
                 Msg *out, FhLoad *r)
{
    Buf e(perm, 128);
    print(&e, "message ");
    print(&e, (i64)ix + 1);
    if (x->type != JSON_OBJECT) {
        print(&e, " is not an object");
        return finish(&e);
    }
    i64  seq  = jsonint(jsonget(x, "seq"), 0);
    Msg *o    = fhfind(old, seq, hint);
    Json *rj  = jsonget(x, "role");
    if (rj->type==JSON_MISSING && o) {
        *out = *o;  // a reference
        return {};
    } else if (rj->type == JSON_MISSING) {
        print(&e, " has no role, and no seq of a message there was");
        return finish(&e);
    }
    Str role = jsonstr(rj);
    i32 kind = role=="user" ? ROLE_USER : role=="assistant" ? ROLE_ASSISTANT :
               role=="tool" ? ROLE_TOOL : -1;
    if (kind < 0) {
        print(&e, ": role must be user, assistant or tool");
        return finish(&e);
    }
    Msg m = {};
    if (o && o->role==kind) {
        m = *o;
    } else {
        m.role = kind;
    }
    switch (kind) {
    case ROLE_USER:
    case ROLE_TOOL: {
        Json *t = jsonget(x, "text");
        if (t->type != JSON_STRING) {
            print(&e, ": text must be a string");
            return finish(&e);
        }
        m.text = clone(perm, jsonstr(t));
        if (kind == ROLE_TOOL) {
            Json *c = jsonget(x, "call");
            if (c->type!=JSON_STRING || !c->str.len) {
                print(&e, ": a tool result needs the call it answers");
                return finish(&e);
            }
            m.callid = clone(perm, jsonstr(c));
            m.error  = jsonbool(jsonget(x, "error"), 0);
            if (!(jsonstr(jsonget(x, "image")) == m.image)) {
                m.image   = {};  // taken out: never one the file names anew
                m.imgread = 0;
                m.pages   = 0;
                m.images  = {};
            }
        } else {
            // Attachments go with their names taken out, never come back
            m.images = jsonget(x, "images")->type==JSON_MISSING ? Slice<MsgImage>{} : m.images;
            m.files  = jsonget(x, "files")->type==JSON_MISSING ? Slice<MsgFile>{} : m.files;
        }
    } break;
    case ROLE_ASSISTANT: {
        Json *bl = jsonget(x, "blocks");
        if (bl->type != JSON_ARRAY) {
            print(&e, ": an assistant message needs its blocks");
            return finish(&e);
        }
        Slice<Block> was = m.blocks;
        iz           red = 0;  // the next redacted block of the old one
        m.blocks = {};
        for (Json *k = bl->child; k; k = k->next) {
            Block b = {};
            Str   t = jsonstr(jsonget(k, "type"));
            if (t == "text") {
                b.type = BLOCK_TEXT;
                b.text = clone(perm, jsonstr(jsonget(k, "text")));
            } else if (t == "call") {
                b.type = BLOCK_CALL;
                b.id   = clone(perm, jsonstr(jsonget(k, "id")));
                b.name = clone(perm, jsonstr(jsonget(k, "name")));
                b.args = clone(perm, jsonstr(jsonget(k, "args")));
                if (!b.id.len || !b.name.len) {
                    print(&e, ": a call needs its id and name");
                    return finish(&e);
                }
            } else if (t == "think") {
                // Only as it was, with its signature: reasoning the model
                // rewrote is no longer the server's, which would refuse it
                Str  text = jsonstr(jsonget(k, "text"));
                b32  kept = 0;
                for (iz i = 0; i<was.len && !kept; i++) {
                    if (was[i].type==BLOCK_THINK && was[i].text==text) {
                        b    = was[i];
                        kept = 1;
                    }
                }
                if (!kept) {
                    r->dropped++;
                    continue;
                }
            } else if (t == "redacted") {
                while (red<was.len && was[red].type!=BLOCK_REDACTED) {
                    red++;
                }
                if (red == was.len) {
                    r->dropped++;
                    continue;
                }
                b = was[red++];
            } else {
                print(&e, ": a block's type must be text, call, think or redacted");
                return finish(&e);
            }
            m.blocks = push(perm, m.blocks, b);
        }
    } break;
    }
    if (o && fhsame(&m, o)) {
        m = *o;  // all of it, the fields the file leaves out too
    } else {
        m.floor = FLOOR_NONE;
        m.imgb64 = {};
    }
    *out = m;
    return {};
}

// A result for each call still pending, saying it was taken out.
static Slice<Msg> fhsettle(Arena *perm, Slice<Msg> out, Slice<Str> *pending,
                           i32 *repaired)
{
    for (iz i = 0; i < pending->len; i++) {
        Msg m = {};
        m.role   = ROLE_TOOL;
        m.callid = (*pending)[i];
        m.text   = "(This call's result was taken out of the context.)";
        out = push(perm, out, m);
        (*repaired)++;
    }
    *pending = {};
    return out;
}

// Pair each call with one result: a result whose call is not in the
// assistant message before it is dropped, and a call left without one
// gets one saying so. The conversation begins with the user.
static Slice<Msg> fhpair(Arena *perm, Slice<Msg> in, i32 *repaired)
{
    Slice<Msg> out     = {};
    Slice<Str> pending = {};
    for (iz i = 0; i < in.len; i++) {
        Msg *m = &in[i];
        if (m->role == ROLE_TOOL) {
            iz at = -1;
            for (iz k = 0; k<pending.len && at<0; k++) {
                at = pending[k]==m->callid ? k : -1;
            }
            if (at < 0) {
                (*repaired)++;
                continue;
            }
            pending[at] = pending[pending.len-1];
            pending.len--;
            out = push(perm, out, *m);
            continue;
        }
        out = fhsettle(perm, out, &pending, repaired);
        if (m->role==ROLE_ASSISTANT && !m->blocks.len) {
            continue;  // nothing left of it
        }
        out = push(perm, out, *m);
        if (m->role == ROLE_ASSISTANT) {
            for (iz k = 0; k < m->blocks.len; k++) {
                if (m->blocks[k].type == BLOCK_CALL) {
                    pending = push(perm, pending, m->blocks[k].id);
                }
            }
        }
    }
    out = fhsettle(perm, out, &pending, repaired);
    if (!out.len || out[0].role!=ROLE_USER) {
        Msg first = {};
        first.role = ROLE_USER;
        first.text = "(The start of the conversation was taken out of the context.)";
        Slice<Msg> r = {};
        r = push(perm, r, first);
        for (iz i = 0; i < out.len; i++) {
            r = push(perm, r, out[i]);
        }
        out = r;
    }
    return out;
}

// The conversation an edit leaves, in perm, from a messages array, then
// tail (what came since the file was written) after it. Not taken (err)
// unless every message makes sense.
static FhLoad fhload(Arena *perm, Json *arr, Slice<Msg> old, Slice<Msg> tail)
{
    FhLoad r = {};
    if (arr->type != JSON_ARRAY) {
        r.err = "it must be {\"messages\": [...]}";
        return r;
    }
    Slice<Msg> got  = {};
    iz         hint = 0;
    iz         ix   = 0;
    for (Json *x = arr->child; x; x = x->next, ix++) {
        Msg m   = {};
        Str err = fhmsg(perm, x, ix, old, &hint, &m, &r);
        if (err.len) {
            r     = {};
            r.err = err;
            return r;
        }
        got = push(perm, got, m);
    }
    for (iz i = 0; i < tail.len; i++) {
        got = push(perm, got, tail[i]);
    }
    r.msgs = fhpair(perm, got, &r.repaired);
    return r;
}

// The same from context.json's text.
static FhLoad fhloadtext(Arena *perm, Arena scratch, Str text, Slice<Msg> old,
                         Slice<Msg> tail)
{
    JsonDoc d = jsonparse(&scratch, text);
    if (!d.ok) {
        FhLoad r = {};
        Buf    b(perm, 128 + d.err.len);
        print(&b, "it is not valid JSON (");
        print(&b, d.err);
        print(&b, " at byte ");
        print(&b, (i64)d.off);
        print(&b, ")");
        r.err = finish(&b);
        return r;
    }
    Json *arr = d.root->type==JSON_ARRAY ? d.root : jsonget(d.root, "messages");
    return fhload(perm, arr, old, tail);
}

// The record of an adopted edit: the conversation, each message the
// edit left as it was (one of old's, unchanged) a reference alone.
static void fhputlog(JsonOut *w, Slice<Msg> now, Slice<Msg> old)
{
    putkey(w, "messages");
    putarray(w);
    iz hint = 0;
    for (iz i = 0; i < now.len; i++) {
        Msg *o = fhfind(old, now[i].seq, &hint);
        fhputmsg(w, &now[i], o && fhsame(o, &now[i]));
    }
    putend(w);
}

struct FhMeter {
    i64 step;
    i64 context;   // tokens of the last request's prompt, or the estimate
    i64 window;    // the model's, 0 if unknown
    i64 in;        // the session's prompt tokens, cached ones included
    i64 cached;
    i64 out;
    i64 microusd;
    i64 unpriced;  // requests with no price known
    i64 ms;        // into the turn
    Str note;      // what became of an edit, if anything
};

static void fhgrouped(Buf *b, i64 n)
{
    u8  d[24];
    i32 len = 0;
    n = n<0 ? 0 : n;
    do {
        d[len++] = (u8)('0' + n%10);
        n /= 10;
    } while (n);
    for (i32 i = len-1; i >= 0; i--) {
        putbyte(b, d[i]);
        if (i && i%3==0) {
            putbyte(b, ',');
        }
    }
}

// The meter's line, after the conversation in each request.
static Str fhmeter(Arena *a, FhMeter *m)
{
    Buf b(a, 256 + m->note.len);
    if (m->note.len) {
        print(&b, "[harness] ");
        print(&b, m->note);
        putbyte(&b, '\n');
    }
    print(&b, "[meter] step ");
    print(&b, m->step);
    print(&b, " | context ");
    fhgrouped(&b, m->context);
    if (m->window) {
        print(&b, " / ");
        fhgrouped(&b, m->window);
    }
    print(&b, " tokens | in ");
    fhgrouped(&b, m->in);
    print(&b, " (cached ");
    fhgrouped(&b, m->cached);
    print(&b, ") out ");
    fhgrouped(&b, m->out);
    if (m->microusd>0 || !m->unpriced) {
        i64 cents = (m->microusd + 5000) / 10000;
        print(&b, " | $");
        print(&b, cents/100);
        putbyte(&b, '.');
        printpad(&b, cents%100, 2);
        if (m->unpriced) {
            print(&b, " (some requests unpriced)");
        }
    } else {
        print(&b, " | cost unknown");
    }
    i64 tenths = m->ms / 6000;  // tenths of a minute
    print(&b, " | ");
    print(&b, tenths/10);
    putbyte(&b, '.');
    print(&b, tenths%10);
    print(&b, " min this turn");
    return finish(&b);
}
