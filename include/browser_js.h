#ifndef GOROS_BROWSER_JS_H
#define GOROS_BROWSER_JS_H

#include "browser_engine.h"

/*
 * GOROS 2.4 - Freestanding JavaScript Calisma Zamani + Web API
 *   - Lexer + Recursive-Descent Parser & Evaluator (int64_t, FPU/SSE gerektirmez)
 *   - Degiskenler (var/let/const), fonksiyonlar, arrow fonksiyonlar, if/else, while, for, try/catch
 *   - Nesneler, diziler, JSON.parse
 *   - Web API: document (createElement, createTextNode, getElementById, querySelector, body, head, title)
 *              Element (appendChild, setAttribute, getAttribute, textContent, innerHTML, className, id, style, attachShadow)
 *              customElements (define, get)
 *              Promise (resolve, reject, then, catch + microtask kuyrugu)
 *              fetch(url) (be_engine_t->fetch_cb ile gercek HTTP/HTTPS baglantisi)
 *              window, console.log
 */

int be_js_run_all(be_engine_t* eng);
int be_js_eval(be_engine_t* eng, const char* src, uint32_t len);

#endif /* GOROS_BROWSER_JS_H */
