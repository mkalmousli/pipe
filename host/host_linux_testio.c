// Included by host_linux.c. Drives the window without a person: timed input and screenshots.
//   PIPE_SCRIPT=file     lines "<ms> <what>": key NAME | text WORDS | move X Y | down X Y | up X Y |
//                        wheel DX DY | open URL | quit. '#' starts a comment. Times must not go backwards.
//   PIPE_SHOT=/dir/a-%d.ppm  PIPE_SHOT_AT=500,2000   what is on screen at these times; %d is 0, 1, ...
#ifdef PIPE_LINUX_MAIN
static const struct { const char *name; int key; } key_names_linux[] = {
    {"ENTER", PIPE_KEY_ENTER}, {"ESCAPE", PIPE_KEY_ESCAPE}, {"SPACE", PIPE_KEY_SPACE}, {"BACKSPACE", PIPE_KEY_BACKSPACE},
    {"TAB", PIPE_KEY_TAB}, {"DELETE", PIPE_KEY_DELETE}, {"UP", PIPE_KEY_UP}, {"DOWN", PIPE_KEY_DOWN}, {"LEFT", PIPE_KEY_LEFT},
    {"RIGHT", PIPE_KEY_RIGHT}, {"HOME", PIPE_KEY_HOME}, {"END", PIPE_KEY_END}, {"PAGE_UP", PIPE_KEY_PAGE_UP},
    {"PAGE_DOWN", PIPE_KEY_PAGE_DOWN}, {"BACK", PIPE_KEY_BACK}, {"MENU", PIPE_KEY_MENU}, {"PLAY_PAUSE", PIPE_KEY_PLAY_PAUSE},
    {"SEARCH", PIPE_KEY_SEARCH}, {"F11", PIPE_KEY_F11}
};

static u64 test_deadline_linux(const Linux *w, u64 ms) { return w->start + ms * 1000000; }

static void add_action_linux(Linux *w, u64 ms, PipeEvent event)
{
    if (!(w->n_actions & (w->n_actions + 1)))   // full at 0, 1, 3, 7, ...
        w->actions = xrealloc(w->actions, mul_size(2 * w->n_actions + 1, sizeof *w->actions));
    w->actions[w->n_actions++] = (LinuxAction){ms, event};
}

static bool pair_linux(Str s, float *x, float *y)
{
    i64 a, b;
    Str first = str_cut(&s, ' ');
    if (!str_i64(first, &a) || !str_i64(str_trim(s), &b) || llabs(a) > 100000 || llabs(b) > 100000) return false;
    *x = (float)a;
    *y = (float)b;
    return true;
}

static bool action_linux(Linux *w, u64 ms, Str what, Str arg)
{
    PipeEvent e = {0};
    if (str_eq(what, S("quit"))) return add_action_linux(w, ms, e), true;   // PIPE_EV_NONE
    if (str_eq(what, S("key"))) {
        if (arg.n == 1) e.key = arg.p[0];
        for (int i = 0; i < COUNT(key_names_linux); ++i)
            if (str_eq(arg, str(key_names_linux[i].name))) e.key = key_names_linux[i].key;
        if (!e.key) return false;
        e.type = PIPE_EV_KEY_DOWN;
        add_action_linux(w, ms, e);
        e.type = PIPE_EV_KEY_UP;
    } else if (str_eq(what, S("text")) || str_eq(what, S("open"))) {
        e.type = what.p[0] == 't' ? PIPE_EV_TEXT : PIPE_EV_OPEN_URL;
        e.text = str_c(&w->paths, arg);
    } else if (str_eq(what, S("wheel"))) {
        // Over the place the last move went to.
        for (size_t i = w->n_actions; i-- > 0;)
            if (w->actions[i].event.type == PIPE_EV_POINTER_MOVE) {
                e.x = w->actions[i].event.x;
                e.y = w->actions[i].event.y;
                break;
            }
        e.type = PIPE_EV_WHEEL;
        if (!pair_linux(arg, &e.dx, &e.dy)) return false;
    } else {
        e.type = str_eq(what, S("move")) ? PIPE_EV_POINTER_MOVE : str_eq(what, S("down")) ? PIPE_EV_POINTER_DOWN :
                 str_eq(what, S("up")) ? PIPE_EV_POINTER_UP : PIPE_EV_NONE;
        if (e.type == PIPE_EV_NONE || !pair_linux(arg, &e.x, &e.y)) return false;
    }
    add_action_linux(w, ms, e);
    return true;
}

static bool testio_linux(Linux *w)
{
    const char *at = getenv("PIPE_SHOT_AT"), *script = getenv("PIPE_SCRIPT");
    w->shot_pattern = getenv("PIPE_SHOT");
    i64 ms, last = 0;
    for (Str rest = str(w->shot_pattern ? at : NULL); rest.n;) {
        if (!str_i64(str_cut(&rest, ','), &ms) || ms < last || w->n_shots == COUNT(w->shots)) return false;
        w->shots[w->n_shots++] = (u64)(last = ms);
    }
    if (!script) return true;
    Buf text = {0};
    if (!file_read(script, 1 << 20, &text)) return false;
    bool ok = true;
    int number = 0;
    last = 0;
    for (Str rest = {text.p, text.n}; ok && rest.n;) {
        Str line = str_trim(str_cut(&rest, '\n'));
        ++number;
        if (!line.n || line.p[0] == '#') continue;
        Str time = str_cut(&line, ' '), what = str_cut(&line, ' ');
        ok = str_i64(time, &ms) && ms >= last && ms < 1000000000 && action_linux(w, (u64)ms, what, str_trim(line));
        last = ms;
        if (!ok) LOGE("%s:%d is not a script line", script, number);
    }
    buf_free(&text);
    return ok;
}

static void run_script_linux(Linux *w)
{
    u64 now = now_ns();
    while (w->action < w->n_actions && test_deadline_linux(w, w->actions[w->action].ms) <= now) {
        PipeEvent e = w->actions[w->action++].event;
        if (e.type == PIPE_EV_NONE) w->quit = true;
        else {
            e.touch = w->form == PIPE_FORM_TOUCH;   // the form is not known yet when the script is read
            enqueue_linux(w, e);
        }
    }
}

static bool write_shot_linux(Linux *w, int number, const Buf *image)
{
    Buf path = {0};
    const char *mark = strstr(w->shot_pattern, "%d");
    if (mark) {
        buf_add(&path, w->shot_pattern, (size_t)(mark - w->shot_pattern));
        buf_fmt(&path, "%d%s", number, mark + 2);
    } else buf_str(&path, w->shot_pattern);
    bool ok = file_write_atomic(path.p, image->p, image->n);
    if (!ok) LOGE("Could not write %s.", path.p);
    buf_free(&path);
    return ok;
}

// After drawing and before the swap, so the back buffer holds exactly what is about to be shown.
static void capture_linux(Linux *w, int end)
{
    if (w->shot >= end) return;
    void (*read_pixels)(int, int, int, int, unsigned, unsigned, void *);
    *(void **)&read_pixels = gl_proc_linux(&w->host, "glReadPixels");
    size_t width = (size_t)w->width, height = (size_t)w->height, row = mul_size(width, 4);
    if (!read_pixels) {
        w->shot_failed = true;
        w->shot = end;
        return;
    }
    u8 *rgba = xalloc(mul_size(row, height));
    read_pixels(0, 0, w->width, w->height, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, rgba);
    Buf image = {0};
    buf_fmt(&image, "P6\n%d %d\n255\n", w->width, w->height);
    size_t head = image.n;
    image.p = xrealloc(image.p, head + mul_size(width * 3, height) + 1);
    image.cap = head + width * 3 * height + 1;
    for (size_t y = height; y-- > 0;)
        for (size_t x = 0; x < width; ++x, image.n += 3) memcpy(image.p + image.n, rgba + y * row + x * 4, 3);
    image.p[image.n] = 0;
    for (; w->shot < end; ++w->shot)
        if (!write_shot_linux(w, w->shot, &image)) w->shot_failed = true;
    free(rgba);
    buf_free(&image);
}

static void close_testio_linux(Linux *w)
{
    free(w->actions);
    w->actions = NULL;
}
#endif
