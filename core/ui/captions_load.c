// Fetches caption files, each on a thread of its own that ends by itself or when it is cancelled.
#include <stdlib.h>

#include "ui.h"

struct CaptionLoad {
    CaptionLoad *next;
    PipeHost *host;
    Http *http;
    char *url;
    Thread thread;
    Cancel cancel;
    atomic_bool done;
    Captions result;     // written before `done`
    bool ok;
};

static void *run(void *arg)
{
    CaptionLoad *l = arg;
    HttpRequest rq = {.url = l->url, .max_body = CAPTIONS_MAX_BYTES, .cancel = &l->cancel};
    HttpResponse rs = {0};
    if (http_fetch(l->http, &rq, &rs) == HTTP_OK && rs.status == 200)
        l->ok = captions_parse(&l->result, (Str){rs.body.p, rs.body.n});
    buf_free(&rs.body);
    atomic_store(&l->done, true);
    l->host->wake(l->host);
    return NULL;
}

void caption_loads_cancel(Ui *ui)
{
    for (CaptionLoad *l = ui->w.loads; l; l = l->next)
        atomic_store(&l->cancel.stop, true);
}

void caption_load_start(Ui *ui, const Track *t)
{
    caption_loads_cancel(ui);
    CaptionLoad *l = NEW(CaptionLoad);
    *l = (CaptionLoad){.next = ui->w.loads, .host = ui->host, .http = ui->http, .url = xstrdup(t->url)};
    atomic_init(&l->cancel.stop, false);
    atomic_init(&l->done, false);
    ui->w.loads = l;
    if (!thread_start(&l->thread, "captions", run, l))
        atomic_store(&l->done, true);
}

void caption_loads_update(Ui *ui)
{
    for (CaptionLoad **at = &ui->w.loads; *at;) {
        CaptionLoad *l = *at;
        if (!atomic_load(&l->done)) {
            at = &l->next;
            continue;
        }
        *at = l->next;
        thread_join(&l->thread);
        if (atomic_load(&l->cancel.stop)) {
            captions_free(&l->result);
        } else if (l->ok) {
            captions_free(&ui->w.captions);
            ui->w.captions = l->result;
        } else {
            captions_free(&l->result);
            ui->w.track = -1;
            ui_toast(ui, T_CAPTIONS_FAILED);
        }
        free(l->url);
        free(l);
    }
}

bool caption_loads_stopped(Ui *ui)
{
    caption_loads_update(ui);
    return !ui->w.loads;
}
