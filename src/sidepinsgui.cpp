// Sessions sidebar: drawing the pinned sections (sidepins.cpp) above
// the tree, and what the tree's rows need to recede when quiet. Part of
// ui.cpp, included before drawsessrow.
//
// This is free and unencumbered software released into the public domain.

// Whether a session runs a turn, as the sidebar's tree has it (not an
// ask, as app.cpp's sessbusy counts).
static b32 sessturn(GuiSession *s)
{
    View *v = s->view;
    if (s->readonly) {
        return 0;
    }
    return v ? v->busy : s->state!=LIVE_IDLE && s->state!=LIVE_CLOSED;
}

static i64 sessjobs(GuiSession *s)
{
    return s->view ? s->view->jobsrun : s->jobs;
}

static b32 sessasks(GuiSession *s)
{
    return s->view && s->view->asks && !s->readonly;
}

// Each session's subagents at work and asking (kidsbusy, kidsasking),
// counted up every parent above them, for this frame.
static void pincount(Gui *g, Slice<GuiSession *> sess)
{
    for (iz i = 0; i < sess.len; i++) {
        sess[i]->kidsbusy   = 0;
        sess[i]->kidsasking = 0;
    }
    for (iz i = 0; i < sess.len; i++) {
        GuiSession *s    = sess[i];
        b32         busy = sessturn(s) || sessjobs(s)>0;
        b32         asks = sessasks(s);
        if (!busy && !asks) {
            continue;
        }
        GuiSession *up = sessup(g, s);
        for (i32 d = 0; up && d < SIDE_DEPTH; d++) {
            up->kidsbusy   += busy;
            up->kidsasking += asks;
            up = sessup(g, up);
        }
    }
}

// A session's key for the pinned sections, stable across frames.
static u64 pinkey(Arena a, GuiSession *s)
{
    return hash(concat(&a, concat(&a, hostkey(&a, s->host, {}), "|"), s->sid));
}

// Whether a row in the tree recedes: a session with nothing to show,
// not at work, not asking, not unread, nothing under it at work.
static b32 sessquiet(GuiSession *s, b32 unread)
{
    b32 ro = s->readonly || (!s->view && s->locked);
    return !unread && !ro && !sessasks(s) && !s->kidsasking && !sessturn(s) &&
           !sessjobs(s) && !s->kidsbusy;
}

// What a pinned entry says under its title: why it is there, as it
// stands now.
static void pinnote(Gui *g, Arena *a, Pen *b, GuiSession *s, b32 unread, i64 nowms)
{
    Palette *pal   = g->pal;
    View    *v     = s->view;
    i32      state = v ? v->state : s->state;
    if (sessasks(s)) {
        pen(b, "needs an answer", STYLE_BOLD, pal->amber);
        return;
    } else if (s->kidsasking) {
        pen(b, "a subagent needs an answer", STYLE_BOLD, pal->amber);
        return;
    }
    b32 any = 0;
    if (sessturn(s)) {
        pen(b, livelabel(v, state), STYLE_BOLD, sesscolor(pal, state));
        any = 1;
    }
    if (sessjobs(s) > 0) {
        Buf q(a, 32);
        print(&q, any ? Str("  ") : Str(""));
        print(&q, sessjobs(s));
        print(&q, sessjobs(s)==1 ? Str(" job") : Str(" jobs"));
        pen(b, finish(&q), STYLE_BOLD, pal->sessstatus);
        any = 1;
    }
    if (s->kidsbusy > 0) {
        Buf q(a, 48);
        print(&q, any ? Str("  ") : Str(""));
        print(&q, (i64)s->kidsbusy);
        print(&q, s->kidsbusy==1 ? Str(" subagent working") : Str(" subagents working"));
        pen(b, finish(&q), STYLE_BOLD, pal->sessstatus);
        any = 1;
    }
    if (!any && unread && s->lastact) {
        Buf q(a, 48);
        print(&q, "finished ");
        printage(g, &q, nowms - s->lastact);
        print(&q, " ago");
        pen(b, finish(&q), 0, pal->sessdetail);
        any = 1;
    }
    if (!any) {
        pen(b, livelabel(v, state), STYLE_BOLD, sesscolor(pal, state));
    }
}

// A pinned entry: its dot, its title, why it is there and where it
// works. A click opens it, as its row in the tree does, and its menu is
// the row's.
static void drawpinrow(Gui *g, Arena a, GuiSession *s, i32 pin, i64 nowms)
{
    f32         sc    = g->scale;
    ImDrawList *dl    = ImGui::GetWindowDrawList();
    f32         lineh = ImGui::GetTextLineHeight();
    f32         small = smallsize(&g->fonts);
    Palette    *pal   = g->pal;
    b32         unread = sessunread(g, s);

    ImGui::PushID("pin");
    pushstr(s->sid);
    ImVec2 p   = ImGui::GetCursorScreenPos();
    f32    w   = ImGui::GetContentRegionAvail().x;
    b32    sel = s == g->sess;
    if (ImGui::Selectable("##p", sel, 0, v2(0, 2*lineh + 4*sc))) {
        pickclear(g);
        g->pickanchor = s;
        sessgo(g, s);
    }
    Str title = sesstitle(s);
    axname(g, title);
    axselected(g, sel);
    itemnamed(g, concat(&a, pin==PIN_TURN ? Str("your turn ") : Str("working "), title));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        tipnow("%s", pin==PIN_TURN ? "Waiting for you: open it to read it, or answer it.\n"
                                     "It is in the list below too."
                                   : "At work. It is in the list below too.");
    }
    if (uirclicked(g)) {
        ImGui::OpenPopup("##pinmenu");
    }
    if (ImGui::BeginPopup("##pinmenu")) {
        g->menusess = s;
        sessitems(g, a, s);
        ImGui::EndPopup();
    }

    b32 turn  = sessasks(s) || s->kidsasking || (unread && !sessturn(s));
    u32 dot   = pin==PIN_TURN || turn ? pal->amber : pal->sessstatus;
    f32 dx    = sidedotx(g, p.x, 0);
    drawdot(dl, v2(dx, p.y + 2*sc + lineh/2), (pin==PIN_TURN ? 4.5f : 3.5f)*sc, dot);
    f32 x = dx + 11*sc;
    Pen t = {dl, &g->fonts, x, p.y + 2*sc, p.x + w, g->fonts.size};
    pen(&t, title, unread || turn ? STYLE_BOLD : 0, pal->sesstitle);
    Pen b = {dl, &g->fonts, x, p.y + 2*sc + lineh, p.x + w, small};
    pinnote(g, &a, &b, s, unread, nowms);
    Str where = sesswhere(&a, s);
    if (where.len) {
        pen(&b, "  ", 0, pal->sessdetail);
        pen(&b, where, 0, pal->sessdetail);
    }
    ImGui::PopID();
    ImGui::PopID();
}

// A section's heading: its name, how many, and for "Your turn" a way
// to mark them all read.
static void drawpinhead(Gui *g, Arena a, i32 pin, Slice<GuiSession *> sess,
                        Slice<PinOut> out)
{
    f32         sc  = g->scale;
    ImDrawList *dl  = ImGui::GetWindowDrawList();
    Palette    *pal = g->pal;
    Str         name = pin==PIN_TURN ? Str("Your turn") : Str("Working");
    i32         n    = 0;
    b32         any  = 0;  // unread among them, to mark read
    for (iz i = 0; i < out.len; i++) {
        if (out[i].pin == pin) {
            n++;
            any |= pin==PIN_TURN && sessunread(g, sess[out[i].sess]);
        }
    }
    ImVec2 p = ImGui::GetCursorScreenPos();
    f32    w = ImGui::GetContentRegionAvail().x;
    f32    h = ImGui::GetTextLineHeight() + 4*sc;
    Buf    c(&a, 16);
    print(&c, "  ");
    print(&c, (i64)n);
    Pen t = {dl, &g->fonts, p.x + 4*sc, p.y + 2*sc, p.x + w, g->fonts.size};
    pen(&t, name, STYLE_BOLD, pal->sesstitle);
    pen(&t, finish(&c), 0, pal->sessdetail);
    axname(g, concat(&a, name, " (heading)"));
    if (any) {
        char const *label = "Mark all read";
        f32 bw = ImGui::CalcTextSize(label).x + 2*ImGui::GetStyle().FramePadding.x;
        ImGui::SetCursorScreenPos(v2(p.x + w - bw, p.y));
        ImGui::PushStyleColor(ImGuiCol_Button, 0);
        ImGui::PushStyleColor(ImGuiCol_Text, pal->sessdetail);
        if (ImGui::SmallButton(label)) {
            for (iz i = 0; i < out.len; i++) {
                if (out[i].pin == PIN_TURN) {
                    sessseen(g, sess[out[i].sess]);
                }
            }
        }
        ImGui::PopStyleColor(2);
        itemnamed(g, "mark all read");
        itemtip("Mark every session here read: those that ask stay until answered");
        ImGui::SetCursorScreenPos(p);
    }
    ImGui::Dummy(v2(w, h));
}

// The pinned sections, above the tree: "Your turn", then "Working",
// each shown only with something in it, unless turned off. hold keeps
// the entries where they were (sidepins).
static void drawpins(Gui *g, Arena a, Slice<GuiSession *> sess, b32 hold, i64 nowms)
{
    pincount(g, sess);
    if (g->sidenopins) {
        g->pinheldlen = 0;
        return;
    }
    Slice<PinSess> in = {};
    for (iz i = 0; i < sess.len; i++) {
        GuiSession *s = sess[i];
        PinSess     e = {};
        e.key      = pinkey(a, s);
        e.root     = !sessparent(s).len && !sessremote(s);
        e.live     = !s->archived && !s->trashed && !s->readonly && !(!s->view && s->locked);
        e.unread   = e.root && e.live && sessunread(g, s);
        e.asks     = sessasks(s);
        e.kidasks  = s->kidsasking > 0;
        e.active   = sessturn(s);
        e.jobs     = sessjobs(s);
        e.kidsbusy = s->kidsbusy;
        e.at       = s->sortat ? s->sortat : s->lastact;
        in = push(&a, in, e);
    }
    Slice<PinOut> out = sidepins(&a, in, {g->pinheld, g->pinheldlen}, hold);
    g->pinheldlen = 0;
    for (iz i = 0; i < out.len && g->pinheldlen < PIN_HELDMAX; i++) {
        g->pinheld[g->pinheldlen++] = PinHeld{in[out[i].sess].key, out[i].pin};
    }
    if (!out.len) {
        return;
    }
    for (i32 pin = PIN_TURN; pin <= PIN_WORK; pin++) {
        b32 open = 0;
        for (iz i = 0; i < out.len; i++) {
            if (out[i].pin != pin) {
                continue;
            }
            if (!open) {
                drawpinhead(g, a, pin, sess, out);
                axlist(g, (u32)hash(pin==PIN_TURN ? Str("##pins turn") : Str("##pins work")),
                       pin==PIN_TURN ? Str("Your turn") : Str("Working"));
                open = 1;
            }
            drawpinrow(g, a, sess[out[i].sess], pin, nowms);
        }
        if (open) {
            axlistend(g);
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
        }
    }
}
