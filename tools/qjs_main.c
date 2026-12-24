// The JavaScript program yt-dlp starts for YouTube's puzzles: `qjs --script FILE`. Small on purpose: no
// interactive prompt and no modules. yt-dlp recognises it by the first line of --help (utils/_jsruntime.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"
#include "quickjs-libc.h"

static int run(const char *path, int argc, char **argv)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return fprintf(stderr, "qjs: out of memory\n"), 2;
    js_std_init_handlers(rt);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        js_std_free_handlers(rt);
        JS_FreeRuntime(rt);
        return fprintf(stderr, "qjs: out of memory\n"), 2;
    }
    JS_SetHostPromiseRejectionTracker(rt, js_std_promise_rejection_tracker, NULL);
    js_std_add_helpers(ctx, argc, argv);
    size_t size = 0;
    uint8_t *text = js_load_file(ctx, &size, path);
    int code = 0;
    if (!text) {
        perror(path);
        code = 1;
    } else {
        JSValue v = JS_Eval(ctx, (const char *)text, size, path, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(v)) {
            js_std_dump_error(ctx);
            code = 1;
        }
        JS_FreeValue(ctx, v);
        js_free(ctx, text);
        if (!code) code = js_std_loop(ctx) ? 1 : 0;  // promises and timers
    }
    if (fflush(stdout)) code = 1;
    js_std_free_handlers(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return code;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "--script")) return run(argv[2], argc - 2, argv + 2);
    printf("QuickJS-ng version %s\nusage: qjs --script FILE [ARGUMENT...]\n", JS_GetVersion());
    return argc == 2 && !strcmp(argv[1], "--help") ? 0 : 1;
}
