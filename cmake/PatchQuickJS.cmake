# Правки QuickJS-ng для лимита времени вызова плагина (engine/script/src/script_engine.cpp), перенос
# исправлений из master QuickJS-ng, которых нет в выпуске (правки 5–25), и исправления, которых нет и в master
# (правки 26–31).
#
# Исходники в _deps не меняются: их папку делят сборки и рабочие копии (FETCHCONTENT_SOURCE_DIR_QUICKJS), а
# архив исходников — тот же, что у QuickJS-ng. Исправленный quickjs.c пишется в папку сборки (только если
# текст изменился — иначе всё пересобиралось бы при каждой настройке), собирается он, а заголовки
# по-прежнему берутся из _deps. Так собирают все платформы: Linux, Windows (MSVC) и Android (тот же CMake из
# Gradle).
#
# Каждая правка — замена куска текста, который в исходнике должен найтись ровно один раз. Новая версия
# QuickJS-ng с другим текстом останавливает настройку: правки нужно пересмотреть (может, они уже не нужны). У
# каждой перенесённой правки (5–25) хотя бы один заменяемый кусок в master уже другой: выпуск с исправлением
# остановит настройку, и правку тогда нужно убрать.

# В переменной text_var заменить anchor на replacement; anchor должен встретиться ровно один раз.
function(rccfrg_quickjs_replace text_var what anchor replacement)
    string(LENGTH "${anchor}" anchor_length)
    string(LENGTH "${${text_var}}" length)
    string(REPLACE "${anchor}" "" without "${${text_var}}")
    string(LENGTH "${without}" without_length)
    math(EXPR count "(${length} - ${without_length}) / ${anchor_length}")
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Правка QuickJS-ng «${what}»: исходный текст найден в quickjs.c ${count} раз, а не "
                            "один, — версия QuickJS-ng изменилась, пересмотрите правки в cmake/PatchQuickJS.cmake")
    endif()
    string(REPLACE "${anchor}" "${replacement}" patched "${${text_var}}")
    set(${text_var} "${patched}" PARENT_SCOPE)
endfunction()

# ${source_dir}/quickjs.c с правками → output.
function(rccfrg_patch_quickjs source_dir output)
    set(source "${source_dir}/quickjs.c")
    file(READ "${source}" text)
    # git на Windows с core.autocrlf отдаёт исходники с CRLF, а куски текста правок — с LF.
    string(REPLACE "\r\n" "\n" text "${text}")

    # 1. Прерывание после лимита — на каждой проверке. Обработчик прерывания QuickJS зовёт раз в
    # JS_INTERRUPT_COUNTER_INIT проверок (вход в функцию, переход цикла; правка 3): __js_poll_interrupts начинает
    # счётчик заново и тогда, когда обработчик прервал код, а регулярное выражение зовёт обработчик по своему
    # счётчику и счётчик QuickJS не трогает. А исключение «interrupted» не ловится try/catch, но сам QuickJS его
    # забирает из кода плагина, который зовёт изнутри встроенного: return() итератора при выходе из for…of по
    # исключению, исполнитель new Promise и задача thenable (прерывание становится отклонённым обещанием). Из
    # async-функции оно уходит дальше: js_async_function_resume исключение, которое не ловится, обещанию не
    # отдаёт. Цикл с try/catch вокруг такого кода звал его снова — и следующее прерывание через счётчик проверок
    # приходилось на него же: вызов шёл вечно. Теперь после любого прерывания (JS_ThrowInterrupted — его бросают и
    # проверка, и регулярное выражение) счётчик — 1: обработчик зовётся на каждой следующей проверке, пока не
    # ответит 0 (следующий вызов плагина), и забранное прерывание сменяется новым на ближайшем входе в код плагина.
    # Без правки движок доводил счётчик до 1 сам — тысячами пустых вызовов на каждое прерывание после лимита. После
    # лимита прерван и вызов, которым QuickJS сам сообщает о прерывании, — reject обещания модуля
    # (js_evaluate_module, загрузка модуля import()), а его результат QuickJS не проверяет: обещание остаётся без
    # вердикта, а прерывание — в среде, хотя вызов вернулся без ошибки. Движок считает такое исключение ошибкой
    # этого вызова (Impl::stale в engine/script/src/script_engine.cpp).
    rccfrg_quickjs_replace(text "прерывание на каждой проверке" [=[
static void JS_ThrowInterrupted(JSContext *ctx)
{
    JS_ThrowInternalError(ctx, "interrupted");
    JS_SetUncatchableError(ctx, ctx->rt->current_exception);
}
]=] [=[
static void JS_ThrowInterrupted(JSContext *ctx)
{
    JS_ThrowInternalError(ctx, "interrupted");
    JS_SetUncatchableError(ctx, ctx->rt->current_exception);
    /* rccfrg: после прерывания — обработчик на каждой проверке (cmake/PatchQuickJS.cmake, правка 1). */
    ctx->interrupt_counter = 1;
}
]=])

    # 2. Прерывание из dispose переменной using — сразу дальше. OP_using_dispose забирает исключение dispose
    # и идёт по списку переменных дальше, а в конце бросает его — или SuppressedError, если исключений было
    # больше одного. Прерывание не ловится try/catch, а SuppressedError ловится: вызов, упёршийся в лимит в
    # dispose, кончался ошибкой, которую плагин ловил и шёл дальше. И каждый следующий dispose после лимита
    # прерывался на входе, но стоил создания двух ошибок со стеком; переменных using — до 65 535 в функции, а
    # кадров генераторов, связанных yield*, — сколько хватит стека: выход из такой цепочки шёл минуту. Теперь
    # исключение, которое не ловится (прерывание, InternalError), прекращает список и уходит дальше само:
    # остальные переменные не освобождаются — как и при таком исключении в теле блока, где QuickJS не идёт в
    # обработчик блока вовсе. Значение error_state остаётся на стеке кадра — его освободит выход из кадра.
    # OP_using_dispose_merge (await using) правка не нужна: туда попадают только через обработчик
    # исключения (OP_catch), а исключение, которое не ловится, его пропускает. DisposableStack и
    # AsyncDisposableStack (js_dispose_resources) у плагинов убраны — их не правим.
    rccfrg_quickjs_replace(text "using: прерывание из dispose" [=[
                if (JS_IsException(ret)) {
                    JSValue new_error = JS_GetException(ctx);
                    if (!JS_IsUninitialized(error_state)) {
]=] [=[
                if (JS_IsException(ret)) {
                    JSValue new_error;
                    /* rccfrg: исключение, которое не ловится, — сразу дальше (cmake/PatchQuickJS.cmake, правка 2). */
                    if (JS_IsUncatchableError(rt->current_exception))
                        goto exception;
                    new_error = JS_GetException(ctx);
                    if (!JS_IsUninitialized(error_state)) {
]=])

    # 3. Обработчик прерывания — раз в 100 проверок, а не в 10 000. Со встроенной операцией, которая сама время не
    # проверяет (replace строки в мегабайт, BigInt), на каждом шаге цикл шёл после лимита до 10 000 проверок:
    # replace строки в мегабайт — 12 секунд при лимите 100 мс, BigInt — минуты. Обработчик движка — одно чтение
    # часов (30 нс): тесный цикл зовёт его в сотню раз чаще, а медленнее не стал (замер — в пределах шума). Сама
    # такая операция по-прежнему не прерывается.
    rccfrg_quickjs_replace(text "проверка времени раз в 100 проверок" [=[
#define JS_INTERRUPT_COUNTER_INIT 10000
]=] [=[
/* rccfrg: обработчик прерывания — раз в 100 проверок (cmake/PatchQuickJS.cmake, правка 3). */
#define JS_INTERRUPT_COUNTER_INIT 100
]=])

    # 4. Снять задачи, не выполняя (rccfrg_JS_DropPendingJobs). Задачи вызова движок выполняет в том же вызове
    # (Impl::runJobs), а после лимита каждая прерывалась бы на первой проверке — но и прерывание стоит создания
    # ошибки со стеком, в 3–5 раз дороже, чем поставить задачу: задачи, поставленные за лимит (queueMicrotask в
    # цикле), снимались втрое-вчетверо дольше лимита. Теперь после лимита они освобождаются, как в
    # JS_FreeRuntime. В quickjs.h функции нет — её объявляет engine/script/src/script_engine.cpp.
    rccfrg_quickjs_replace(text "снять задачи" [=[
bool JS_IsJobPending(JSRuntime *rt)
{
    return !list_empty(&rt->job_list);
}
]=] [=[
bool JS_IsJobPending(JSRuntime *rt)
{
    return !list_empty(&rt->job_list);
}

/* rccfrg: снять задачи, не выполняя их, — как JS_FreeRuntime; число снятых (cmake/PatchQuickJS.cmake,
   правка 4). */
size_t rccfrg_JS_DropPendingJobs(JSRuntime *rt);
size_t rccfrg_JS_DropPendingJobs(JSRuntime *rt)
{
    size_t count = 0;
    while (!list_empty(&rt->job_list)) {
        JSJobEntry *e = list_entry(rt->job_list.next, JSJobEntry, link);
        int i;
        list_del(&e->link);
        for(i = 0; i < e->argc; i++)
            JS_FreeValueRT(rt, e->argv[i]);
        js_free_rt(rt, e);
        count++;
    }
    return count;
}
]=])

    # 5. Описание модуля освобождается с последней ссылкой на него — перенос исправления из master QuickJS-ng
    # (коммит c40c431 «Fix use-after-free of a module with a pending top-level await», 15.11.2026; в выпуске 0.18.0
    # его нет). Значение модуля (JS_TAG_MODULE) держит ссылку на описание, а js_free_module_def освобождал описание,
    # сколько бы ссылок ни осталось. Такие значения держат обработчики, которые QuickJS ставит обещаниям модуля:
    # import() (JS_LoadModuleInternal) и выполнение модуля с await верхнего уровня (js_execute_async_module). Пока
    # обещание без вердикта — await верхнего уровня ещё ждёт или выполнение модуля прервал лимит, — обработчики
    # живы, а при освобождении среды (выход из игры, перезапуск плагинов при горячей перезагрузке) контекст и его
    # список модулей уходят раньше них: обработчик уменьшал счётчик ссылок в освобождённой памяти
    # (heap-use-after-free в JS_FreeRuntime под ASan). Хватало одного import() модуля, чей await верхнего уровня
    # ещё ждёт, повторного import() модуля, прерванного лимитом, или главного модуля плагина, который ждёт
    # обещание, достижимое из кода (событие игры, которого ещё не было). Теперь js_free_module_def освобождает
    # содержимое описания, убирает его из списка и снимает ссылку списка, а память уходит с последней ссылкой
    # (js_free_value_rt). JS_ReadModule брал на одно значение две ссылки — описание утекало бы, — теперь одну
    # (модули из байт-кода движок не читает; правка — как в QuickJS-ng). В выпуске с этим исправлением
    # заменяемого текста нет — настройка остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "модуль: последняя ссылка (значение)" [=[
    case JS_TAG_MODULE:
        abort(); /* never freed here */
        break;
]=] [=[
    case JS_TAG_MODULE:
        /* rccfrg: последняя ссылка — только после js_free_module_def: свою держит список модулей контекста
           (cmake/PatchQuickJS.cmake, правка 5). */
        {
            JSModuleDef *m = JS_VALUE_GET_PTR(v);
            if (m->link.next != NULL)
                abort();
            js_free_rt(rt, m);
        }
        break;
]=])
    rccfrg_quickjs_replace(text "модуль: последняя ссылка (описание)" [=[
    list_del(&m->link);
    js_free(ctx, m);
}
]=] [=[
    list_del(&m->link);
    /* rccfrg: значение модуля может пережить описание — снять ссылку списка, память уходит с последней
       ссылкой, а до неё в описании ничего висящего (cmake/PatchQuickJS.cmake, правка 5). */
    memset(m, 0, sizeof(*m));
    if (--JS_REF_COUNT(m) == 0)
        js_free(ctx, m);
}
]=])
    rccfrg_quickjs_replace(text "модуль: последняя ссылка (чтение)" [=[
    obj = js_dup(JS_MKPTR(JS_TAG_MODULE, m));
    if (bc_get_leb128_int(s, &m->req_module_entries_count))
        goto fail;
    obj = JS_NewModuleValue(ctx, m);
]=] [=[
    /* rccfrg: на одно значение — одна ссылка (cmake/PatchQuickJS.cmake, правка 5). */
    obj = JS_NewModuleValue(ctx, m);
    if (bc_get_leb128_int(s, &m->req_module_entries_count))
        goto fail;
]=])
    rccfrg_quickjs_replace(text "модуль: последняя ссылка (ошибка чтения)" [=[
    return obj;
 fail:
    if (m) {
        js_free_module_def(ctx, m);
    }
    return JS_EXCEPTION;
}
]=] [=[
    return obj;
 fail:
    if (m) {
        js_free_module_def(ctx, m);
        JS_FreeValue(ctx, obj); /* rccfrg: правка 5 */
    }
    return JS_EXCEPTION;
}
]=])

    # 6. Map и Set: clear(), когда удалённую запись держит только итератор, — перенос коммита b15a5f1 из master
    # QuickJS-ng (15.11.2026, «Fix use-after-free in Map.prototype.clear and Set.prototype.clear»; в выпуске
    # 0.18.0 его нет). js_map_clear шёл по записям, запомнив следующую (list_for_each_safe), а удаление записи
    # освобождает её ключ и значение — и с ними, бывает, итератор, который один держал следующую, уже удалённую
    # запись: clear() брал её из освобождённой памяти. Хватает обычного кода плагина (тест «Map и Set: clear()…» в
    # engine/script/tests/script_tests.cpp). Теперь запись на время удаления держится, а следующая берётся после.
    rccfrg_quickjs_replace(text "Map и Set: clear() с итератором" [=[
    struct list_head *el, *el1;
    JSMapRecord *mr;

    if (!s)
        return JS_EXCEPTION;
    list_for_each_safe(el, el1, &s->records) {
        mr = list_entry(el, JSMapRecord, link);
        map_delete_record(ctx->rt, s, mr);
    }
    return JS_UNDEFINED;
}
]=] [=[
    struct list_head *el;
    JSMapRecord *mr;

    if (!s)
        return JS_EXCEPTION;
    /* rccfrg: удаление записи может освободить следующую — её держал только итератор в ключе или значении
       удаляемой; запись держится, а следующая берётся после удаления (cmake/PatchQuickJS.cmake, правка 6). */
    el = s->records.next;
    while (el != &s->records) {
        mr = list_entry(el, JSMapRecord, link);
        mr->ref_count++;
        map_delete_record(ctx->rt, s, mr);
        el = el->next;
        map_decref_record(ctx->rt, mr);
    }
    return JS_UNDEFINED;
}
]=])

    # 7. Генератор, захваченный до первого шага, — перенос коммита 9520aeb из master QuickJS-ng (15.11.2026, «Fix
    # use-after-free of a generator captured during its prologue»; в выпуске 0.18.0 его нет). Ссылка на переменную
    # кадра генератора (замыкание, объект arguments) держит сам генератор — так кадр живёт, пока жива ссылка. Но
    # объект генератора QuickJS создаёт после пролога функции, а пролог уже создаёт такие ссылки: объект
    # arguments, связанный с параметрами, замыкания в значениях параметров по умолчанию (над this, arguments,
    # параметром). Они генератор не держали: генератор, достижимый только из своего кадра, сборщик циклов
    # освобождал, а arguments или замыкание обращались к нему. Сборщик циклов идёт сам, когда растёт память, —
    # хватает кода плагина (тест «Генератор, захваченный до первого шага…» в engine/script/tests/script_tests.cpp).
    # Теперь, когда объект генератора создан, ссылки пролога тоже его держат, как и созданные позже.
    rccfrg_quickjs_replace(text "генератор: ссылки пролога (описание)" [=[
       as stack_frame->cur_gc_obj (valid while open). This is a *snapshot* of
       cur_gc_obj != NULL taken at creation, NOT rederived at read time:
       cur_gc_obj transitions NULL -> owner (it is set only after a
       generator's initial resume), so var_refs created during the prologue
       (e.g. mapped `arguments`) must stay non-coro even though cur_gc_obj is
       later set. Cleared when the var_ref is detached; the ref is released on
       detach/free. */
]=] [=[
       as stack_frame->cur_gc_obj (valid while open). The flag says whether
       this var_ref holds that reference; it is NOT rederived from
       cur_gc_obj at read time. For a generator, cur_gc_obj is only set
       after the initial resume: the var_refs created before that (mapped
       `arguments`, closures in parameter initialisers) are adopted by
       async_func_set_gc_obj() (rccfrg: cmake/PatchQuickJS.cmake, правка 7).
       Cleared when the var_ref is detached; the ref is released on
       detach/free. */
]=])
    rccfrg_quickjs_replace(text "генератор: ссылки пролога (функция)" [=[
static void async_func_mark(JSRuntime *rt, JSAsyncFunctionState *s,
                            JS_MarkFunc *mark_func)
{
]=] [=[
/* rccfrg: владелец кадра генератора, когда объект генератора создан; ссылки на переменные кадра, созданные
   прологом (arguments, замыкания в значениях параметров), тоже держат генератор, как и созданные после
   (cmake/PatchQuickJS.cmake, правка 7). */
static void async_func_set_gc_obj(JSRuntime *rt, JSAsyncFunctionState *s,
                                  JSGCObjectHeader *gc_obj)
{
    JSStackFrame *sf = &s->frame;
    int i;

    sf->cur_gc_obj = gc_obj;
    for(i = 0; i < sf->var_ref_count; i++) {
        JSVarRef *var_ref = sf->var_refs[i];
        if (var_ref && !var_ref->is_coro) {
            var_ref->is_coro = true;
            JS_REF_COUNT(gc_obj)++;
            add_gc_object(rt, &var_ref->header, JS_GC_OBJ_TYPE_VAR_REF);
        }
    }
}

static void async_func_mark(JSRuntime *rt, JSAsyncFunctionState *s,
                            JS_MarkFunc *mark_func)
{
]=])
    rccfrg_quickjs_replace(text "генератор: ссылки пролога (генератор)" [=[
    /* the body only starts running on the first next(); root captured
       locals against the generator object from now on (the initial resume
       above only reaches OP_initial_yield, before any user code) */
    s->func_state.frame.cur_gc_obj = &JS_VALUE_GET_OBJ(obj)->header;
]=] [=[
    /* rccfrg: и ссылки пролога (cmake/PatchQuickJS.cmake, правка 7). */
    async_func_set_gc_obj(ctx->rt, &s->func_state,
                          &JS_VALUE_GET_OBJ(obj)->header);
]=])
    rccfrg_quickjs_replace(text "генератор: ссылки пролога (асинхронный генератор)" [=[
    /* root captured locals against the async generator object (the initial
       resume above only reaches OP_initial_yield, before any user code) */
    s->func_state.frame.cur_gc_obj = &s->generator->header;
]=] [=[
    /* rccfrg: и ссылки пролога (cmake/PatchQuickJS.cmake, правка 7). */
    async_func_set_gc_obj(ctx->rt, &s->func_state, &s->generator->header);
]=])

    # 8. Цикл импорта с модулем, который не разрешился, — перенос коммита a71d444 из master QuickJS-ng (15.11.2026,
    # «Fix use-after-free of a module that failed to resolve»; в выпуске 0.18.0 его нет). js_resolve_module
    # отмечает модуль разрешённым до того, как разрешит его импорты, — так кончается цикл импорта. Когда импорт
    # потом не находится, описание модуля освобождается, а модуль того же цикла, разрешённый в промежутке,
    # оставался загруженным и разрешённым, с указателем на освобождённое описание: import() его потом обращался к
    # освобождённой памяти (с правкой 5 — к обнулённому описанию). Хватает import() в команде плагина: a.js
    # импортирует b.js и модуль, которого нет, b.js — a.js (тест «Цикл импорта с модулем, которого нет…» в
    # engine/script/tests/script_tests.cpp). Теперь при ошибке отметка снимается, а перед освобождением модуля
    # модули, которые импортируют его прямо или через другие, становятся неразрешёнными и забывают указатель на
    # него — их разрешат заново, когда понадобятся; так же — перед освобождением неразрешённых модулей разом.
    rccfrg_quickjs_replace(text "импорт: неразрешённый модуль (объявление)" [=[
static void js_free_module_def(JSContext *ctx, JSModuleDef *m);
]=] [=[
static void js_free_module_def(JSContext *ctx, JSModuleDef *m);
static void js_unresolve_modules(JSContext *ctx, JSModuleDef *failed);
]=])
    rccfrg_quickjs_replace(text "импорт: неразрешённый модуль (освобождение неразрешённых)" [=[
static void js_free_modules(JSContext *ctx, JSFreeModuleEnum flag)
{
    struct list_head *el, *el1;
]=] [=[
static void js_free_modules(JSContext *ctx, JSFreeModuleEnum flag)
{
    struct list_head *el, *el1;
    /* rccfrg: модуль, который импортирует неразрешённый, тоже неразрешённый и уходит с ним — у него указатель на
       него (cmake/PatchQuickJS.cmake, правка 8). */
    if (flag == JS_FREE_MODULE_NOT_RESOLVED)
        js_unresolve_modules(ctx, NULL);
]=])
    rccfrg_quickjs_replace(text "импорт: неразрешённый модуль (разрешение)" [=[
        if (!m1)
            return -1;
        rme->module = m1;
        /* already done in js_host_resolve_imported_module() except if
           the module was loaded with JS_EvalBinary() */
        if (js_resolve_module(ctx, m1) < 0)
            return -1;
    }
    return 0;
}
]=] [=[
        if (!m1)
            goto fail;
        rme->module = m1;
        /* already done in js_host_resolve_imported_module() except if
           the module was loaded with JS_EvalBinary() */
        if (js_resolve_module(ctx, m1) < 0)
            goto fail;
    }
    return 0;
 fail:
    /* rccfrg: отметку ставили заранее, чтобы кончился цикл импорта (cmake/PatchQuickJS.cmake, правка 8). */
    m->resolved = false;
    return -1;
}

/* rccfrg: модули отмечаются разрешёнными раньше своих импортов — так кончается цикл импорта. Когда разрешение
   не удалось, модуль такого цикла остаётся отмеченным, хотя импортирует, прямо или нет, неразрешённый: отметка
   снимается. failed (если не NULL) — модуль, который сейчас освободят: другие модули забывают указатель на него
   и разрешатся заново, когда понадобятся (cmake/PatchQuickJS.cmake, правка 8). */
static void js_unresolve_modules(JSContext *ctx, JSModuleDef *failed)
{
    struct list_head *el;
    bool changed;
    int i;

    if (failed)
        failed->resolved = false;
    do {
        changed = false;
        list_for_each(el, &ctx->loaded_modules) {
            JSModuleDef *m = list_entry(el, JSModuleDef, link);
            if (!m->resolved)
                continue;
            for(i = 0; i < m->req_module_entries_count; i++) {
                JSModuleDef *m1 = m->req_module_entries[i].module;
                if (m1 && !m1->resolved) {
                    m->resolved = false;
                    changed = true;
                    break;
                }
            }
        }
    } while (changed);
    if (failed) {
        list_for_each(el, &ctx->loaded_modules) {
            JSModuleDef *m = list_entry(el, JSModuleDef, link);
            for(i = 0; i < m->req_module_entries_count; i++) {
                if (m->req_module_entries[i].module == failed)
                    m->req_module_entries[i].module = NULL;
            }
        }
    }
}
]=])
    rccfrg_quickjs_replace(text "импорт: неразрешённый модуль (ошибка компиляции)" [=[
 fail1:
    /* XXX: should free all the unresolved dependencies */
    if (m)
        js_free_module_def(ctx, m);
    return JS_EXCEPTION;
}
]=] [=[
 fail1:
    if (m) {
        /* rccfrg: на него могут указывать модули, разрешённые, пока разрешался он (цикл импорта;
           cmake/PatchQuickJS.cmake, правка 8). */
        js_unresolve_modules(ctx, m);
        js_free_module_def(ctx, m);
    }
    return JS_EXCEPTION;
}
]=])

    # 9. FinalizationRegistry.prototype.unregister, когда удерживаемое значение — цель другой записи, — перенос
    # коммита b3f3934 из master QuickJS-ng (15.11.2026, «Fix use-after-free in
    # FinalizationRegistry.prototype.unregister»; в выпуске 0.18.0 его нет). unregister шёл по записям, запомнив
    # следующую, и освобождал удерживаемое значение подходящей записи — а оно бывает целью следующей записи того же
    # реестра, и та освобождалась вместе с ним: unregister брал её из освобождённой памяти. У плагинов
    # FinalizationRegistry нет (prepareGlobals), а у формул — есть: хватает формулы в базе данных (тест «Формула:
    # FinalizationRegistry.unregister…» в engine/script/tests/expression_tests.cpp). Теперь подходящие записи сначала
    # снимаются из списка, потом освобождаются.
    rccfrg_quickjs_replace(text "FinalizationRegistry: unregister" [=[
    struct list_head *el, *el1;
    bool removed = false;
    list_for_each_safe(el, el1, &frd->entries) {
        JSFinRecEntry *fre = list_entry(el, JSFinRecEntry, link);
        if (js_same_value(ctx, fre->token, token)) {
            list_del(&fre->link);
            delete_finrec_weakref(ctx->rt, fre);
            js_finrec_free(ctx->rt, fre);
            removed = true;
        }
    }

    return js_bool(removed);
}
]=] [=[
    struct list_head *el, *el1;
    struct list_head removed;
    bool found;

    /* rccfrg: освобождение удерживаемого значения может освободить цель другой записи реестра — и запись с ней:
       сначала подходящие записи снимаются из списка, потом освобождаются (cmake/PatchQuickJS.cmake, правка 9). */
    init_list_head(&removed);
    list_for_each_safe(el, el1, &frd->entries) {
        JSFinRecEntry *fre = list_entry(el, JSFinRecEntry, link);
        if (js_same_value(ctx, fre->token, token)) {
            list_del(&fre->link);
            delete_finrec_weakref(ctx->rt, fre);
            list_add_tail(&fre->link, &removed);
        }
    }
    found = !list_empty(&removed);
    list_for_each_safe(el, el1, &removed) {
        JSFinRecEntry *fre = list_entry(el, JSFinRecEntry, link);
        list_del(&fre->link);
        js_finrec_free(ctx->rt, fre);
    }

    return js_bool(found);
}
]=])

    # 10. Array.prototype.find и его варианты: прерывание между шагами — перенос коммита e22ce4d из master
    # QuickJS-ng (02.11.2026, «Clear Array.find value ownership after release»; в выпуске 0.18.0 его нет).
    # js_array_find освобождал элемент, проверенный на шаге, но не забывал его, а прерывание на проверке
    # следующего шага (js_poll_interrupts) уводило в выход с ошибкой, который освобождал элемент ещё раз: массив
    # держал освобождённый объект. С лимитом времени вызова хватает find, который упёрся в лимит (тест «Лимит
    # времени: прерывание внутри Array.prototype.find…» в engine/script/tests/script_tests.cpp).
    rccfrg_quickjs_replace(text "Array.prototype.find: прерывание между шагами" [=[
        JS_FreeValue(ctx, val);
        JS_FreeValue(ctx, index_val);
    }
    JS_FreeValue(ctx, obj);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)
        return js_int32(-1);
]=] [=[
        JS_FreeValue(ctx, val);
        /* rccfrg: выход по прерыванию на следующем шаге освобождал бы его снова (cmake/PatchQuickJS.cmake,
           правка 10). */
        val = JS_UNDEFINED;
        JS_FreeValue(ctx, index_val);
    }
    JS_FreeValue(ctx, obj);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)
        return js_int32(-1);
]=])

    # 11. replace регулярным выражением с пустой строкой: lastIndex — до байт-кода, — перенос коммита 3d5cb14 из
    # master QuickJS-ng (02.11.2026, «Fix RegExp deletion bytecode lifetime»; в выпуске 0.18.0 его нет).
    # JS_RegExpDelete брал байт-код выражения, а потом читал lastIndex — и valueOf в нём мог перекомпилировать
    # выражение (compile): replace шёл по освобождённому байт-коду. Хватает кода плагина (тест «Регулярное
    # выражение, перекомпилированное из lastIndex…» в engine/script/tests/script_tests.cpp). Теперь lastIndex
    # читается первым — всегда, как и требует стандарт.
    rccfrg_quickjs_replace(text "RegExp: lastIndex до байт-кода" [=[
    str = JS_VALUE_GET_STRING(str_val);
    re_bytecode = str8(re->bytecode);
    re_flags = lre_get_flags(re_bytecode);
    if ((re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) == 0) {
        last_index = 0;
    } else {
        val = JS_GetProperty(ctx, this_val, JS_ATOM_lastIndex);
        if (JS_IsException(val) || JS_ToLengthFree(ctx, &last_index, val))
            goto fail;
    }
]=] [=[
    str = JS_VALUE_GET_STRING(str_val);
    /* rccfrg: valueOf в lastIndex может перекомпилировать выражение — байт-код после него
       (cmake/PatchQuickJS.cmake, правка 11). */
    val = JS_GetProperty(ctx, this_val, JS_ATOM_lastIndex);
    if (JS_IsException(val) || JS_ToLengthFree(ctx, &last_index, val))
        goto fail;
    re_bytecode = str8(re->bytecode);
    re_flags = lre_get_flags(re_bytecode);
    if ((re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) == 0) {
        last_index = 0;
    }
]=])

    # 12. Сборка с санитайзерами Clang — без своего распределителя мелких блоков QuickJS: каждый блок — от malloc,
    # и ASan ловит обращение к освобождённому мелкому объекту (перенос коммита 011bb50 из master QuickJS-ng,
    # 15.11.2026, «Bypass the small-block arena in clang ASan builds»; в выпуске 0.18.0 его нет). Распределитель
    # QuickJS обходит по __SANITIZE_ADDRESS__, а его определяет только GCC; Clang (пресет linux-asan) отвечает
    # лишь __has_feature(address_sanitizer) — и обращение к освобождённому мелкому блоку (правки 5–11 и 13–21)
    # сборка с санитайзерами видела, только если оно ломало что-то ещё (assert QuickJS, UBSan). На обычные сборки
    # правка не влияет. Заменяемый текст — вместе со строкой перед проверкой: в master между ними — блок, который
    # определяет __SANITIZE_ADDRESS__ под Clang. В выпуске с этим исправлением заменяемого текста нет — настройка
    # остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "санитайзер Clang: без распределителя мелких блоков" [=[
#define JS_ARENA_FREE_NIL          0xffff

#if defined(__SANITIZE_ADDRESS__) || defined(FORCE_GC_AT_MALLOC)
]=] [=[
#define JS_ARENA_FREE_NIL          0xffff

/* rccfrg: и под ASan Clang — без распределителя мелких блоков (cmake/PatchQuickJS.cmake, правка 12). */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define RCCFRG_QUICKJS_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(RCCFRG_QUICKJS_ASAN) || defined(FORCE_GC_AT_MALLOC)
]=])

    # 13. String.prototype.normalize и localeCompare: функция выделения памяти своего типа — перенос коммита
    # e58d48a из master QuickJS-ng (15.11.2026, «Fix function pointer type mismatch in normalize() and
    # localeCompare()»; в выпуске 0.18.0 его нет). unicode_normalize получал js_realloc_rt и js_realloc,
    # приведённые к DynBufReallocFunc *, а первый параметр у них — JSRuntime * и JSContext *, не void *: вызов
    # функции через указатель другого типа — неопределённое поведение. Сборка с санитайзерами Clang (пресет
    # linux-asan: -fsanitize=function) останавливается на первом же "é".normalize("NFD") в коде плагина или в
    # формуле, а нехватка памяти внутри normalize кончалась JS_EXCEPTION без исключения в среде (тесты
    # «normalize и localeCompare…» в engine/script/tests/script_tests.cpp и expression_tests.cpp). Теперь —
    # js_dbuf_realloc, обёртка нужного типа. В выпуске с этим исправлением заменяемого текста нет — настройка
    # остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "normalize: функция выделения памяти (localeCompare, первая строка)" [=[
    an = unicode_normalize(&ts, as, an, UNICODE_NFC, ctx,
                           (DynBufReallocFunc *)js_realloc);
]=] [=[
    /* rccfrg: функция выделения памяти своего типа (cmake/PatchQuickJS.cmake, правка 13). */
    an = unicode_normalize(&ts, as, an, UNICODE_NFC, ctx, js_dbuf_realloc);
]=])
    rccfrg_quickjs_replace(text "normalize: функция выделения памяти (localeCompare, вторая строка)" [=[
    bn = unicode_normalize(&ts, bs, bn, UNICODE_NFC, ctx,
                           (DynBufReallocFunc *)js_realloc);
]=] [=[
    /* rccfrg: правка 13 */
    bn = unicode_normalize(&ts, bs, bn, UNICODE_NFC, ctx, js_dbuf_realloc);
]=])
    rccfrg_quickjs_replace(text "normalize: функция выделения памяти (normalize)" [=[
    out_len = unicode_normalize(&out_buf, buf, buf_len, n_type,
                                ctx->rt, (DynBufReallocFunc *)js_realloc_rt);
]=] [=[
    /* rccfrg: функция выделения памяти своего типа; нехватка памяти — с исключением (cmake/PatchQuickJS.cmake,
       правка 13). */
    out_len = unicode_normalize(&out_buf, buf, buf_len, n_type,
                                ctx, js_dbuf_realloc);
]=])

    # 14. for (await using …) только в async-функции — перенос коммита 010d0fb из master QuickJS-ng (15.11.2026,
    # «Reject `for (await using ...)` outside async functions»; в выпуске 0.18.0 его нет). Заголовок for…of
    # принимал await using везде, где await — слово языка, не проверяя, что функция асинхронная, а await — слово
    # языка и в каждой функции модуля, и в статических блоках классов. Такой цикл компилировался в обычную
    # функцию, и его await приостанавливал кадр, который приостановить нельзя: функция возвращалась посреди
    # цикла, её переменные не освобождались (assert в JS_FreeRuntime отладочной сборки при выходе), а замыкания
    # над ними указывали в освободившийся стек (stack-use-after-return под ASan). Хватает функции в модуле
    # плагина или статического блока класса в формуле (тесты «for (await using …) вне async-функции…» в
    # engine/script/tests/script_tests.cpp и «Формула: for (await using …)…» в expression_tests.cpp). Теперь это
    # SyntaxError. В выпуске с этим исправлением заменяемого текста нет — настройка остановится, и правку тогда
    # нужно убрать.
    rccfrg_quickjs_replace(text "for (await using …) вне async-функции" [=[
    if (tok == TOK_AWAIT) {
        int u;
        if (next_token(s))
            return -1;
]=] [=[
    if (tok == TOK_AWAIT) {
        int u;
        /* rccfrg: await — слово языка и в обычных функциях модуля, и в статических блоках классов, где ждать
           нечего (cmake/PatchQuickJS.cmake, правка 14). */
        if (!(s->cur_func->func_kind & JS_FUNC_ASYNC))
            return js_parse_error(s, "unexpected 'await' keyword");
        if (next_token(s))
            return -1;
]=])

    # 15. new super() — SyntaxError, — перенос коммита 01df546 из master QuickJS-ng (15.11.2026, «Reject `new
    # super()`»; в выпуске 0.18.0 его нет). Операнд new разбирается без вызова, и для new super() разбор видел
    # super и «(», отмечал вызов конструктора родителя и ничего не выдавал, а new компилировал свой вызов поверх
    # стека, где не хватало значения. Код забирал значение чужой конструкции: в блоке finally — адрес возврата из
    # него, и интерпретатор шёл по байт-коду с произвольного места (SEGV). Хватает класса в модуле плагина или в
    # формуле (тесты «new super() — SyntaxError…» в engine/script/tests/script_tests.cpp и «Формула: new
    # super()…» в expression_tests.cpp). Теперь это SyntaxError, как в стандарте; new super.x() и new super[x]()
    # работают. В выпуске с этим исправлением заменяемого текста нет — настройка остановится, и правку тогда
    # нужно убрать.
    rccfrg_quickjs_replace(text "new super()" [=[
                return js_parse_error(s, "super() is only valid in a derived class constructor");
            call_type = FUNC_CALL_SUPER_CTOR;
]=] [=[
                return js_parse_error(s, "super() is only valid in a derived class constructor");
            /* rccfrg: new super() — операнд new разбирается без вызова, и для него ничего не выдавалось бы
               (cmake/PatchQuickJS.cmake, правка 15). */
            if (!accept_lparen)
                return js_parse_error(s, "'super' keyword unexpected here");
            call_type = FUNC_CALL_SUPER_CTOR;
]=])

    # 16. Компиляция кончается ошибкой, когда для переменной нет места, — перенос коммита 1a15283 из master
    # QuickJS-ng (15.11.2026, «Fail compilation when a variable slot cannot be allocated»; в выпуске 0.18.0 его
    # нет). add_var, add_arg и add_closure_var бросают SyntaxError, когда у функции уже 65 535 переменных,
    # параметров или переменных замыкания. Разбор это проверяет, а разбор имён (resolve_variables) в основном не
    # может сообщить об ошибке и шёл дальше: не добавленная переменная замыкания (get_closure_var вернул -1)
    # становилась номером 65 535 — за концом массива ссылок кадра (чтение за ним под ASan; путь — через объект
    # переменных прямого eval), а не добавленное неявное имя (arguments, this, new.target, имя функции) —
    # глобальным. Компиляция при этом удавалась, а SyntaxError оставался в среде. Хватает eval в коде плагина:
    # 65 535 переменных — меньше мегабайта текста (тест «Нет места для переменной arguments, this или имени
    # функции…» в engine/script/tests/script_tests.cpp). Теперь ошибка отмечается в описании функции, и
    # js_create_function её проверяет; проверен и add_arg безымянного параметра-деструктуризации. Правка 17
    # пользуется этой отметкой. В выпуске с этим исправлением заменяемого текста нет — настройка остановится, и
    # правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "переменная без места (отметка)" [=[
    bool has_await : 1; /* true if await is used (used in module eval) */

    JSFunctionKindEnum func_kind : 8;
]=] [=[
    bool has_await : 1; /* true if await is used (used in module eval) */
    /* rccfrg: переменную, параметр или переменную замыкания не удалось добавить (предел или нехватка памяти),
       исключение — в среде; разбор имён в основном не может сообщить об ошибке, и её проверяет
       js_create_function (cmake/PatchQuickJS.cmake, правка 16). */
    bool has_compile_error : 1;

    JSFunctionKindEnum func_kind : 8;
]=])
    rccfrg_quickjs_replace(text "переменная без места (add_var)" [=[
    if (fd->var_count >= JS_MAX_LOCAL_VARS) {
        // XXX: add_var() should take JSParseState *s and use js_parse_error
        JS_ThrowSyntaxError(ctx, "too many variables declared (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }
    if (js_resize_array(ctx, (void **)&fd->vars, sizeof(fd->vars[0]),
                        &fd->var_size, fd->var_count + 1))
        return -1;
    vd = &fd->vars[fd->var_count++];
    memset(vd, 0, sizeof(*vd));
    vd->var_name = JS_DupAtom(ctx, name);
    vd->func_pool_idx = -1;
    if (update_var_htab(ctx, fd))
        return -1;
    return fd->var_count - 1;
}
]=] [=[
    if (fd->var_count >= JS_MAX_LOCAL_VARS) {
        // XXX: add_var() should take JSParseState *s and use js_parse_error
        JS_ThrowSyntaxError(ctx, "too many variables declared (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        goto fail;
    }
    if (js_resize_array(ctx, (void **)&fd->vars, sizeof(fd->vars[0]),
                        &fd->var_size, fd->var_count + 1))
        goto fail;
    vd = &fd->vars[fd->var_count++];
    memset(vd, 0, sizeof(*vd));
    vd->var_name = JS_DupAtom(ctx, name);
    vd->func_pool_idx = -1;
    if (update_var_htab(ctx, fd))
        goto fail;
    return fd->var_count - 1;
 fail:
    fd->has_compile_error = true; /* rccfrg: правка 16 */
    return -1;
}
]=])
    rccfrg_quickjs_replace(text "переменная без места (add_arg)" [=[
    if (fd->arg_count >= JS_MAX_LOCAL_VARS) {
        // XXX: add_arg() should take JSParseState *s and use js_parse_error
        JS_ThrowSyntaxError(ctx, "too many parameters in function definition (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }
    if (js_resize_array(ctx, (void **)&fd->args, sizeof(fd->args[0]),
                        &fd->arg_size, fd->arg_count + 1))
        return -1;
    vd = &fd->args[fd->arg_count++];
    memset(vd, 0, sizeof(*vd));
    vd->var_name = JS_DupAtom(ctx, name);
    vd->func_pool_idx = -1;
    return fd->arg_count - 1;
}
]=] [=[
    if (fd->arg_count >= JS_MAX_LOCAL_VARS) {
        // XXX: add_arg() should take JSParseState *s and use js_parse_error
        JS_ThrowSyntaxError(ctx, "too many parameters in function definition (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        goto fail;
    }
    if (js_resize_array(ctx, (void **)&fd->args, sizeof(fd->args[0]),
                        &fd->arg_size, fd->arg_count + 1))
        goto fail;
    vd = &fd->args[fd->arg_count++];
    memset(vd, 0, sizeof(*vd));
    vd->var_name = JS_DupAtom(ctx, name);
    vd->func_pool_idx = -1;
    return fd->arg_count - 1;
 fail:
    fd->has_compile_error = true; /* rccfrg: правка 16 */
    return -1;
}
]=])
    rccfrg_quickjs_replace(text "переменная без места (add_closure_var)" [=[
        JS_ThrowSyntaxError(ctx, "too many closure variables used (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }

    if (js_resize_array(ctx, (void **)&s->closure_var,
                        sizeof(s->closure_var[0]),
                        &s->closure_var_size, s->closure_var_count + 1))
        return -1;
    cv = &s->closure_var[s->closure_var_count++];
    cv->closure_type = closure_type;
    cv->is_const = is_const;
    cv->is_lexical = is_lexical;
    cv->var_kind = var_kind;
    cv->var_idx = var_idx;
    cv->var_name = JS_DupAtom(ctx, var_name);
    return s->closure_var_count - 1;
}
]=] [=[
        JS_ThrowSyntaxError(ctx, "too many closure variables used (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        goto fail;
    }

    if (js_resize_array(ctx, (void **)&s->closure_var,
                        sizeof(s->closure_var[0]),
                        &s->closure_var_size, s->closure_var_count + 1))
        goto fail;
    cv = &s->closure_var[s->closure_var_count++];
    cv->closure_type = closure_type;
    cv->is_const = is_const;
    cv->is_lexical = is_lexical;
    cv->var_kind = var_kind;
    cv->var_idx = var_idx;
    cv->var_name = JS_DupAtom(ctx, var_name);
    return s->closure_var_count - 1;
 fail:
    s->has_compile_error = true; /* rccfrg: правка 16 */
    return -1;
}
]=])
    rccfrg_quickjs_replace(text "переменная без места (get_closure_var)" [=[
        var_idx = get_closure_var(ctx, s->parent, fd, closure_type,
                                  var_idx, var_name,
                                  is_const, is_lexical, var_kind);
        if (var_idx < 0)
            return -1;
]=] [=[
        var_idx = get_closure_var(ctx, s->parent, fd, closure_type,
                                  var_idx, var_name,
                                  is_const, is_lexical, var_kind);
        if (var_idx < 0) {
            s->has_compile_error = true; /* rccfrg: правка 16 */
            return -1;
        }
]=])
    rccfrg_quickjs_replace(text "переменная без места (после разбора имён)" [=[
    if (resolve_variables(ctx, fd))
        goto fail;

#ifdef ENABLE_DUMPS // JS_DUMP_BYTECODE_PASS2
]=] [=[
    if (resolve_variables(ctx, fd))
        goto fail;
    /* rccfrg: переменная, которую разбор имён не смог добавить (cmake/PatchQuickJS.cmake, правка 16). */
    if (fd->has_compile_error)
        goto fail;

#ifdef ENABLE_DUMPS // JS_DUMP_BYTECODE_PASS2
]=])
    rccfrg_quickjs_replace(text "переменная без места (после меток)" [=[
    if (resolve_labels(ctx, fd))
        goto fail;

    if (compute_stack_size(ctx, fd, &stack_size) < 0)
]=] [=[
    if (resolve_labels(ctx, fd))
        goto fail;
    if (fd->has_compile_error) /* rccfrg: правка 16 */
        goto fail;

    if (compute_stack_size(ctx, fd, &stack_size) < 0)
]=])
    rccfrg_quickjs_replace(text "переменная без места (параметр-деструктуризация)" [=[
                    idx = add_arg(ctx, fd, JS_ATOM_NULL);
                    emit_op(s, OP_get_arg);
]=] [=[
                    idx = add_arg(ctx, fd, JS_ATOM_NULL);
                    if (idx < 0) /* rccfrg: правка 16 */
                        goto fail;
                    emit_op(s, OP_get_arg);
]=])

    # 17. Не больше 65 535 захваченных переменных функции — перенос коммита c835951 из master QuickJS-ng
    # (15.11.2026, «Limit the number of captured variables of a function»; в выпуске 0.18.0 его нет). Номер
    # захваченной переменной и их число хранятся в 16 битах, а параметры и переменные ограничены по отдельности, по
    # 65 535: функция, которая захватывает их все (прямой eval, объект arguments, связанный с параметрами), могла
    # захватить до 131 070. Счётчик переходил через 0: кадр получал массив ссылок по усечённому числу, а код
    # обращался за его концом (heap-buffer-overflow). Кадр генератора — в куче, и лимит стека вызов не
    # останавливает: хватает генератора с 65 535 параметрами из eval в коде плагина или в формуле, полмегабайта
    # текста (тесты «Больше 65 535 захваченных переменных…» в engine/script/tests/script_tests.cpp и «Формула:
    # больше 65 535 захваченных переменных…» в expression_tests.cpp). Теперь больше 65 535 — SyntaxError; ошибка
    # отмечается, как в правке 16. В выпуске с этим исправлением заменяемого текста нет — настройка остановится,
    # и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "не больше 65 535 захваченных переменных" [=[
    if (!vd->is_captured) {
        vd->is_captured = 1;
        vd->var_ref_idx = s->var_ref_count++;
    }
]=] [=[
    if (!vd->is_captured) {
        /* rccfrg: номера ссылок на переменные и их число — в 16 битах, а параметры и переменные ограничены по
           отдельности: вместе их больше (cmake/PatchQuickJS.cmake, правка 17). */
        if (s->var_ref_count >= JS_MAX_LOCAL_VARS) {
            if (!s->has_compile_error) {
                JS_ThrowSyntaxError(s->ctx, "too many captured variables (only %d allowed)",
                                    JS_MAX_LOCAL_VARS);
                s->has_compile_error = true;
            }
            return;
        }
        vd->is_captured = 1;
        vd->var_ref_idx = s->var_ref_count++;
    }
]=])

    # 18. Не больше 65 535 переменных замыкания прямого eval — перенос коммита 691775b из master QuickJS-ng
    # (15.11.2026, «Limit the number of closure variables of a direct eval»; в выпуске 0.18.0 его нет). Прямой
    # eval получает переменную замыкания на каждый параметр, переменную и переменную замыкания функции, из которой
    # его зовут: каждых — до 65 535, а их сумма не проверялась, хотя число переменных замыкания хранится в 16
    # битах. Оно усекалось, и код eval читал за концом массива ссылок (SEGV). Кадр генератора — в куче, и лимит
    # стека вызов не останавливает: хватает генератора с 65 530 параметрами и восемью переменными снаружи в коде
    # плагина или в формуле (тесты «Прямой eval с больше чем 65 535 переменными замыкания…» в
    # engine/script/tests/script_tests.cpp и expression_tests.cpp). Теперь — SyntaxError, как в add_closure_var. В
    # выпуске с этим исправлением заменяемого текста нет — настройка остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "не больше 65 535 переменных замыкания прямого eval" [=[
        cv->var_name = JS_DupAtom(ctx, cv0->var_name);
    }
    return 0;
}
]=] [=[
        cv->var_name = JS_DupAtom(ctx, cv0->var_name);
    }
    /* rccfrg: тот же предел, что в add_closure_var: номера и число — в 16 битах, а параметры, переменные и
       переменные замыкания функции ограничены по отдельности (cmake/PatchQuickJS.cmake, правка 18). */
    if (s->closure_var_count > JS_MAX_LOCAL_VARS) {
        JS_ThrowSyntaxError(ctx, "too many closure variables used (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }
    return 0;
}
]=])

    # 19. Прямой eval в области параметров без своих имён — перенос коммита 4589fdb из master QuickJS-ng
    # (15.11.2026, «Fix direct eval in an argument scope without variables»; в выпуске 0.18.0 его нет). OP_eval и
    # OP_apply_eval хранят номер первой переменной своей области в 16 битах как номер + 1, чтобы поместилось -1
    # (переменных нет). Функция со значениями параметров кончает их область отметкой ARG_SCOPE_END (-2), и когда
    # своих имён у области нет, как в ({} = eval("1")) => 0, -2 записывался как 0xffff и читался как переменная
    # 65 534 — далеко за концом переменных функции (SEGV в add_closure_variables). Хватает одной строки кода
    # плагина или формулы (тесты «Прямой eval в значении параметра без имён…» в
    # engine/script/tests/script_tests.cpp и expression_tests.cpp). Теперь 0xffff — эта отметка, а номер
    # переменной, которому нужна та же запись, — SyntaxError. В выпуске с этим исправлением заменяемого текста нет
    # — настройка остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "eval в области параметров (чтение номера)" [=[
#define ARG_SCOPE_INDEX 1
#define ARG_SCOPE_END (-2)

typedef struct JSVarScope {
]=] [=[
#define ARG_SCOPE_INDEX 1
#define ARG_SCOPE_END (-2)

/* rccfrg: номер области OP_eval и OP_apply_eval: 0xFFFF — ARG_SCOPE_END (cmake/PatchQuickJS.cmake, правка 19). */
static inline int eval_scope_operand_decode(int operand)
{
    return operand == 0xFFFF ? ARG_SCOPE_END : operand - 1;
}

typedef struct JSVarScope {
]=])
    rccfrg_quickjs_replace(text "eval в области параметров (OP_eval)" [=[
                scope_idx = get_u16(pc + 2) - 1;
]=] [=[
                scope_idx = eval_scope_operand_decode(get_u16(pc + 2)); /* rccfrg: правка 19 */
]=])
    rccfrg_quickjs_replace(text "eval в области параметров (OP_apply_eval)" [=[
                scope_idx = get_u16(pc) - 1;
]=] [=[
                scope_idx = eval_scope_operand_decode(get_u16(pc)); /* rccfrg: правка 19 */
]=])
    rccfrg_quickjs_replace(text "eval в области параметров (запись номера)" [=[
/* convert global variable accesses to local variables or closure
   variables when necessary */
static __exception int resolve_variables(JSContext *ctx, JSFunctionDef *s)
{
]=] [=[
/* rccfrg: номер области OP_eval и OP_apply_eval — номер её первой переменной + 1 в 16 битах (так помещается -1 —
   переменных нет); 0xFFFF — ARG_SCOPE_END, конец области параметров без своих имён
   (eval_scope_operand_decode). -1 — номер записать нельзя (cmake/PatchQuickJS.cmake, правка 19). */
#define EVAL_SCOPE_ARG_END 0xFFFF

static int eval_scope_operand(JSContext *ctx, int first)
{
    if (first == ARG_SCOPE_END)
        return EVAL_SCOPE_ARG_END;
    if (first + 1 >= EVAL_SCOPE_ARG_END) {
        JS_ThrowSyntaxError(ctx, "too many variables declared (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }
    return first + 1;
}

/* convert global variable accesses to local variables or closure
   variables when necessary */
static __exception int resolve_variables(JSContext *ctx, JSFunctionDef *s)
{
]=])
    rccfrg_quickjs_replace(text "eval в области параметров (OP_eval и OP_apply_eval при разборе имён)" [=[
        case OP_eval: /* convert scope index to adjusted variable index */
            {
                int call_argc = get_u16(bc_buf + pos + 1);
                scope = get_u16(bc_buf + pos + 1 + 2);
                mark_eval_captured_variables(ctx, s, scope);
                dbuf_putc(&bc_out, op);
                dbuf_put_u16(&bc_out, call_argc);
                dbuf_put_u16(&bc_out, s->scopes[scope].first + 1);
            }
            break;
        case OP_apply_eval: /* convert scope index to adjusted variable index */
            scope = get_u16(bc_buf + pos + 1);
            mark_eval_captured_variables(ctx, s, scope);
            dbuf_putc(&bc_out, op);
            dbuf_put_u16(&bc_out, s->scopes[scope].first + 1);
            break;
]=] [=[
        case OP_eval: /* convert scope index to adjusted variable index */
            {
                int call_argc = get_u16(bc_buf + pos + 1);
                int operand;
                scope = get_u16(bc_buf + pos + 1 + 2);
                mark_eval_captured_variables(ctx, s, scope);
                /* rccfrg: правка 19 */
                operand = eval_scope_operand(ctx, s->scopes[scope].first);
                if (operand < 0)
                    goto fail;
                dbuf_putc(&bc_out, op);
                dbuf_put_u16(&bc_out, call_argc);
                dbuf_put_u16(&bc_out, operand);
            }
            break;
        case OP_apply_eval: /* convert scope index to adjusted variable index */
            {
                int operand;
                scope = get_u16(bc_buf + pos + 1);
                mark_eval_captured_variables(ctx, s, scope);
                /* rccfrg: правка 19 */
                operand = eval_scope_operand(ctx, s->scopes[scope].first);
                if (operand < 0)
                    goto fail;
                dbuf_putc(&bc_out, op);
                dbuf_put_u16(&bc_out, operand);
            }
            break;
]=])

    # 20. Атом из среза строки — копия с нулём в конце — перенос коммита 16ae782 из master QuickJS-ng (15.11.2026,
    # «Copy string slices when interning them as atoms»; в выпуске 0.18.0 его нет). Подстрока длиннее 1024 байт —
    # срез, который указывает в строку, из которой взят. __JS_NewAtom делал атомом сам срез, а копию атома другого
    # вида — на len + 1 байт, считая, что за символами идёт ноль. У среза там — следующий символ строки: копия
    # (обычная строка) оставалась без нуля в конце, и JS_ToCStringLen2, js_atof и другие, что читают символы как
    # строку C, шли за конец памяти (heap-buffer-overflow; без санитайзеров parseFloat давал 17 вместо 1), а
    # строка, из которой взят срез-атом, не освобождалась (JS_FreeAtomStruct не отпускает её; утечка). Хватает
    # длинной подстроки — ключа свойства и описания символа — в коде плагина или формуле (тесты «Длинная подстрока
    # — ключ свойства…» в engine/script/tests/script_tests.cpp и «Формула: длинная подстрока…» в
    # expression_tests.cpp). Теперь атомом становится только обычная строка, а срез копируется, с нулём в конце, и
    # освобождается. В выпуске с этим исправлением заменяемого текста нет — настройка остановится, и правку тогда
    # нужно убрать.
    rccfrg_quickjs_replace(text "атом из среза строки" [=[
        if (str->atom_type == 0) {
            p = str;
            p->atom_type = atom_type;
        } else {
            p = js_malloc_rt(rt, sizeof(JSString) +
                             (str->len << str->is_wide_char) +
                             1 - str->is_wide_char);
]=] [=[
        if (str->atom_type == 0 && str->kind == JS_STRING_KIND_NORMAL) {
            p = str;
            p->atom_type = atom_type;
        } else {
            /* rccfrg: str — уже атом другого вида или срез другой строки: копия. Атом владеет своими символами, а
               JS_FreeAtomStruct не освободил бы строку, из которой взят срез (cmake/PatchQuickJS.cmake, правка
               20). */
            size_t size = (size_t)str->len << str->is_wide_char;
            p = js_malloc_rt(rt, sizeof(JSString) + size +
                             1 - str->is_wide_char);
]=])
    rccfrg_quickjs_replace(text "атом из среза строки (копия)" [=[
            memcpy(str8(p), str8(str), (str->len << str->is_wide_char) +
                   1 - str->is_wide_char);
            js_free_string(rt, str);
]=] [=[
            memcpy(str8(p), str8(str), size);
            /* rccfrg: за символами среза нуля нет (правка 20) */
            if (!str->is_wide_char)
                str8(p)[size] = '\0';
            js_free_string(rt, str);
]=])

    # 21. Error.stackTraceLimit: сеттер освобождает прежнее значение — перенос коммита c4336a8 из master
    # QuickJS-ng (01.12.2026, «Free the old value in the Error.stackTraceLimit setter (#1958)»; в выпуске 0.18.0
    # его нет). js_error_set_stackTraceLimit заменял значение, не освобождая прежнее: объект, который присвоили, а
    # потом заменили, утекал, и JS_FreeRuntime в отладочной сборке падал на assert (список объектов сборщика не
    # пуст) — при выходе из игры и редактора и при горячей перезагрузке формул. У плагинов свойство постоянное —
    # движок заменяет его значением 10 до их кода (prepareGlobals; тест «Error.stackTraceLimit — объект, потом
    # число…» в engine/script/tests/script_tests.cpp), а у формул сеттер на месте: хватает формулы в базе данных
    # (тест «Формула: Error.stackTraceLimit…» в expression_tests.cpp). Теперь прежнее значение освобождается, как в
    # сеттере prepareStackTrace рядом; valueOf, который меняет предел, пока стек ошибки его читает, безопасен —
    # JS_ToFloat64 держит свою ссылку. В выпуске с этим исправлением заменяемого текста нет — настройка
    # остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "Error.stackTraceLimit: прежнее значение" [=[
        return JS_ThrowTypeErrorNotAnObject(ctx);
    ctx->error_stack_trace_limit = js_dup(value);
]=] [=[
        return JS_ThrowTypeErrorNotAnObject(ctx);
    JS_FreeValue(ctx, ctx->error_stack_trace_limit); /* rccfrg: правка 21 */
    ctx->error_stack_trace_limit = js_dup(value);
]=])

    # 22. Ключи хешей рантайма — из энтропии ОС: сокращённый перенос коммитов 88623c6 («Seed hash tables and
    # Math.random from OS entropy», 17.11.2026) и 133cafb («Cache RtlGenRandom function pointer», 22.11.2026) из
    # master QuickJS-ng и общая часть правок 23–25 (в выпуске 0.18.0 этого нет). Хеши строк, форм объектов и
    # таблиц свойств в выпуске — без ключа: строки и целые числа, которые попадают в одну корзину, вычисляются
    # заранее, а разбор JSON такой хеш-таблицы не проверяет время — один storage.get данных плагина из подделанного
    # сохранения шёл секунды и минуты (правки 23–25). Правкам 23–25 нужен секрет рантайма, которого не вычислят ни
    # данные, ни код плагина: зерно Map и Set в выпуске — от часов, а их Date.now выдаёт. Из cutils.h master
    # (заголовки остаются из выпуска, и правка пишет его код в quickjs.c): js__random_bytes — getrandom или
    # /dev/urandom на Linux и Android, arc4random_buf на macOS и BSD, RtlGenRandom (SystemFunction036 из
    # advapi32.dll; указатель — в кэше, 133cafb) на Windows — и хеш с ключом wyhash (коммит 9e26de6). Поля
    # рантайма hash_key, shape_hash_mul и prop_hash_seed и их выборка одним вызовом в JS_NewRuntime2 до
    # JS_InitAtoms — как в master после 973e1de и 2bcaace. Не перенесены JS_NewRuntime3 с JSRuntimeOptions
    # (свой источник случайных байт), зерно Math.random и зерно Map и Set из энтропии ОС: движок зовёт
    # JS_NewRuntime, Math.random формул — от генератора боя, а данные в Map и Set движок не кладёт, и их код
    # проверяет время на каждом шаге. Нет случайных байт — JS_NewRuntime возвращает NULL: ScriptEngine и
    # ExpressionEngine пишут ошибку в лог и работают без плагинов и формул. В выпуске с этим исправлением
    # заменяемого текста нет — настройка остановится, и правку тогда нужно убрать (код из cutils.h будет в его
    # cutils.h).
    rccfrg_quickjs_replace(text "ключи хешей (код из cutils.h)" [=[
#include "libregexp.h"
#include "dtoa.h"
]=] [=[
#include "libregexp.h"
#include "dtoa.h"

/* rccfrg: из cutils.h master QuickJS-ng — случайные байты ОС (js__random_bytes, коммиты 88623c6 и 133cafb) и
   хеш с ключом wyhash (коммит 9e26de6); заголовки — из выпуска (cmake/PatchQuickJS.cmake, правка 22). */
#if !defined(_WIN32)
#include <fcntl.h>
#endif
#if defined(__linux__)
#include <sys/syscall.h>
#endif
// msan does not see what a system call made with syscall() writes
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>
#define js__msan_unpoison(p, n) __msan_unpoison(p, n)
#endif
#endif
#if !defined(js__msan_unpoison)
#define js__msan_unpoison(p, n)
#endif

// A keyed hash function for hash tables that hold untrusted input: without
// the key, inputs that collide cannot be computed ahead of time. It is the
// hash that the Go runtime uses for its maps on CPUs without AES
// instructions, memHashFallback() in runtime_hash64.go and runtime_hash32.go
// of go1.27, which is derived from wyhash. The key is WYHASH_KEY_WORDS
// random numbers; 32-bit targets use the low half of the first three.
// |seed| keeps apart the hashes of inputs of different kinds that are
// hashed with the same key.
#define WYHASH_KEY_WORDS 4

#if INTPTR_MAX >= INT64_MAX

#define WYHASH_BLOCK 48
#define WYHASH_BACK 16 // wyhash_finish() reads this far before its input

typedef struct {
    uint64_t seed, seed1, seed2;
} WyHashState;

// The 128-bit product of |a| and |b|, folded to 64 bits. Go leaves out
// |a| and |b|; with them, as in wyhash's "protected" mode, a zero operand
// does not make the result zero no matter what the other one is.
static inline uint64_t wyhash_mix(uint64_t a, uint64_t b)
{
    uint64_t hi, lo;
#if defined(__SIZEOF_INT128__)
    __uint128_t t = (__uint128_t)a * b;
    hi = t >> 64;
    lo = t;
#elif defined(_MSC_VER) && defined(_M_X64)
    lo = _umul128(a, b, &hi);
#elif defined(_MSC_VER) && defined(_M_ARM64)
    hi = __umulh(a, b);
    lo = a * b;
#else
    uint64_t ll = (uint64_t)(uint32_t)a * (uint32_t)b;
    uint64_t lh = (uint64_t)(uint32_t)a * (b >> 32);
    uint64_t hl = (a >> 32) * (uint32_t)b;
    uint64_t hh = (a >> 32) * (b >> 32);
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
    lo = (uint32_t)ll | (mid << 32);
#endif
    return a ^ b ^ hi ^ lo;
}

static inline void wyhash_start(WyHashState *s, const uint64_t *key,
                                uint32_t seed, size_t len)
{
    s->seed = seed ^ key[0];
    s->seed1 = s->seed;
    s->seed2 = s->seed;
}

// |p| is the next WYHASH_BLOCK bytes of the input, with more to follow
static inline void wyhash_block(WyHashState *s, const uint64_t *key,
                                const uint8_t *p)
{
    s->seed = wyhash_mix(get_u64(p) ^ key[1], get_u64(p + 8) ^ s->seed);
    s->seed1 = wyhash_mix(get_u64(p + 16) ^ key[2],
                          get_u64(p + 24) ^ s->seed1);
    s->seed2 = wyhash_mix(get_u64(p + 32) ^ key[3],
                          get_u64(p + 40) ^ s->seed2);
}

// |p| is the last |l| bytes of an input of |len| bytes: all of it if it is
// no longer than WYHASH_BLOCK, else what the blocks left over, at least one
// byte. In that case the WYHASH_BACK bytes before |p| are read again.
static inline uint32_t wyhash_finish(WyHashState *s, const uint64_t *key,
                                     const uint8_t *p, size_t l, size_t len)
{
    uint64_t a, b, seed;

    seed = s->seed;
    if (len == 0) {
        return seed;
    } else if (len < 4) {
        a = p[0] | ((uint64_t)p[len >> 1] << 8) | ((uint64_t)p[len - 1] << 16);
        b = 0;
    } else if (len < 8) {
        a = get_u32(p);
        b = get_u32(p + len - 4);
    } else if (len <= 16) {
        a = get_u64(p);
        b = get_u64(p + len - 8);
    } else {
        if (len > WYHASH_BLOCK)
            seed ^= s->seed1 ^ s->seed2;
        for (; l > 16; l -= 16) {
            seed = wyhash_mix(get_u64(p) ^ key[1], get_u64(p + 8) ^ seed);
            p += 16;
        }
        a = get_u64(p + l - 16);
        b = get_u64(p + l - 8);
    }
    return wyhash_mix(0x1D8E4E27C47D124F ^ len,
                      wyhash_mix(a ^ key[1], b ^ seed));
}

// same as wyhash() of the eight bytes of |x|
static inline uint32_t wyhash_u64(const uint64_t *key, uint32_t seed,
                                  uint64_t x)
{
    return wyhash_mix(0x1D8E4E27C47D124F ^ 8,
                      wyhash_mix(x ^ key[1], x ^ seed ^ key[0]));
}

#else // 32-bit targets

#define WYHASH_BLOCK 8
#define WYHASH_BACK 0

typedef struct {
    uint32_t a, b;
} WyHashState;

static inline void wyhash_mix(WyHashState *s, const uint64_t *key)
{
    uint64_t c;

    c = (uint64_t)(s->a ^ (uint32_t)key[1]) * (s->b ^ (uint32_t)key[2]);
    s->a = c;
    s->b = c >> 32;
}

static inline void wyhash_start(WyHashState *s, const uint64_t *key,
                                uint32_t seed, size_t len)
{
    s->a = seed;
    s->b = (uint32_t)len ^ (uint32_t)key[0];
    wyhash_mix(s, key);
}

// |p| is the next WYHASH_BLOCK bytes of the input, with more to follow
static inline void wyhash_block(WyHashState *s, const uint64_t *key,
                                const uint8_t *p)
{
    s->a ^= get_u32(p);
    s->b ^= get_u32(p + 4);
    wyhash_mix(s, key);
}

// |p| is the last |l| bytes of an input of |len| bytes: all of it if it is
// no longer than WYHASH_BLOCK, else what the blocks left over, at least one
// byte
static inline uint32_t wyhash_finish(WyHashState *s, const uint64_t *key,
                                     const uint8_t *p, size_t l, size_t len)
{
    if (l >= 4) {
        s->a ^= get_u32(p);
        s->b ^= get_u32(p + l - 4);
    } else if (l > 0) {
        s->b ^= p[0] | ((uint32_t)p[l >> 1] << 8) | ((uint32_t)p[l - 1] << 16);
    } else {
        return s->a ^ s->b;
    }
    wyhash_mix(s, key);
    wyhash_mix(s, key);
    return s->a ^ s->b;
}

// same as wyhash() of the eight bytes of |x| when the low half comes first
static inline uint32_t wyhash_u64(const uint64_t *key, uint32_t seed,
                                  uint64_t x)
{
    WyHashState s;

    wyhash_start(&s, key, seed, 8);
    s.a ^= (uint32_t)x;
    s.b ^= (uint32_t)(x >> 32);
    wyhash_mix(&s, key);
    wyhash_mix(&s, key);
    return s.a ^ s.b;
}

#endif

static inline uint32_t wyhash(const uint64_t *key, uint32_t seed,
                              const void *buf, size_t len)
{
    const uint8_t *p = buf;
    WyHashState s;
    size_t l;

    wyhash_start(&s, key, seed, len);
    for (l = len; l > WYHASH_BLOCK; l -= WYHASH_BLOCK) {
        wyhash_block(&s, key, p);
        p += WYHASH_BLOCK;
    }
    return wyhash_finish(&s, key, p, l, len);
}

// To hash an input that is not in one piece. The result is that of
// wyhash() of the whole input.
typedef struct {
    WyHashState s;
    const uint64_t *key;
    size_t len; // of the whole input
    size_t n; // bytes at the end of |buf| that are not hashed yet
    uint8_t buf[WYHASH_BACK + WYHASH_BLOCK];
} WyHash;

// |len| is the number of bytes that wyhash_update() is going to get
static inline void wyhash_init(WyHash *h, const uint64_t *key, uint32_t seed,
                               size_t len)
{
    wyhash_start(&h->s, key, seed, len);
    h->key = key;
    h->len = len;
    h->n = 0;
}

static inline void wyhash_update(WyHash *h, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    size_t n;

    while (len > 0) {
        if (h->n == WYHASH_BLOCK) {
            wyhash_block(&h->s, h->key, h->buf + WYHASH_BACK);
            // keep the bytes that wyhash_finish() reads again
            memcpy(h->buf, h->buf + WYHASH_BLOCK, WYHASH_BACK);
            h->n = 0;
        }
        n = WYHASH_BLOCK - h->n;
        if (n > len)
            n = len;
        memcpy(h->buf + WYHASH_BACK + h->n, p, n);
        h->n += n;
        p += n;
        len -= n;
    }
}

static inline uint32_t wyhash_fini(WyHash *h)
{
    return wyhash_finish(&h->s, h->key, h->buf + WYHASH_BACK, h->n, h->len);
}

// Fills |buf| with |len| bytes from the entropy source of the operating
// system. Returns 0 on success, -1 on failure.
static inline int js__random_bytes(void *buf, size_t len) {
    uint8_t *p = buf;
#if defined(_WIN32)
    typedef BOOLEAN NTAPI rtl_gen_random(PVOID buf, ULONG len);
    static void *volatile cached_fp;
    rtl_gen_random *fn;
    void *fp;
    HMODULE h;
    ULONG n;

    // not using locks to avoid deadlocking; DllMain() and LoadLibraryA()
    // both take out the global loader lock
    fp = InterlockedCompareExchangePointer(&cached_fp, NULL, NULL);
    if (fp)
        goto gen;
    h = LoadLibraryA("advapi32.dll");
    if (!h)
        return -1;
    fp = (void *)GetProcAddress(h, "SystemFunction036"); // RtlGenRandom
    if (!fp) {
        FreeLibrary(h);
        return -1;
    }
    if (InterlockedCompareExchangePointer(&cached_fp, fp, NULL))
        FreeLibrary(h); // lost a benign race with another thread
gen:
    fn = (rtl_gen_random *)fp;
    while (len > 0) {
        n = len > 0x40000000 ? 0x40000000 : (ULONG)len;
        if (!fn(p, n))
            return -1;
        p += n;
        len -= n;
    }
    return 0;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || \
      defined(__NetBSD__) || defined(__DragonFly__)
    arc4random_buf(p, len);
    return 0;
#elif defined(__wasi__) || defined(EMSCRIPTEN) || defined(__EMSCRIPTEN__)
    while (len > 0) {
        size_t n = len > 256 ? 256 : len; // the most getentropy() gives
        if (getentropy(p, n))
            return -1;
        p += n;
        len -= n;
    }
    return 0;
#elif defined(__DJGPP)
    // no entropy source, the clock has to do
    uint64_t x = js__gettimeofday_us() | 1;
    while (len > 0) {
        // xorshift64*
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        *p++ = (x * 0x2545F4914F6CDD1D) >> 56;
        len--;
    }
    return 0;
#else
    ssize_t n;
    int fd;
#if defined(__linux__) && defined(SYS_getrandom)
    // by system call number because older libcs lack the wrapper
    while (len > 0) {
        n = syscall(SYS_getrandom, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break; // old kernel or seccomp filter, try /dev/urandom
        js__msan_unpoison(p, n);
        p += n;
        len -= n;
    }
    if (len == 0)
        return 0;
#endif
    do
        fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return -1;
    while (len > 0) {
        n = read(fd, p, len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        p += n;
        len -= n;
    }
    close(fd);
    return len == 0 ? 0 : -1;
#endif
}
]=])
    rccfrg_quickjs_replace(text "ключи хешей (поля рантайма)" [=[
    int class_count;    /* size of class_array */
    JSClass *class_array;
]=] [=[
    int class_count;    /* size of class_array */
    /* rccfrg: ключи хешей — из энтропии ОС (cmake/PatchQuickJS.cmake, правки 22–25). */
    uint32_t prop_hash_seed; // of the property tables of shapes; 31 bits
    // of strings, Map and Set; used from any context
    uint64_t hash_key[WYHASH_KEY_WORDS];
    uint64_t shape_hash_mul[2]; // odd numbers, as secret as hash_key
    JSClass *class_array;
]=])
    rccfrg_quickjs_replace(text "ключи хешей (случайные байты)" [=[
JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque)
{
    JSRuntime *rt;
    JSMallocState ms;
]=] [=[
JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque)
{
    uint64_t random[3 + WYHASH_KEY_WORDS]; /* rccfrg: правка 22 */
    JSRuntime *rt;
    JSMallocState ms;
]=])
    rccfrg_quickjs_replace(text "ключи хешей (выборка)" [=[
    init_list_head(&rt->job_list);

    if (JS_InitAtoms(rt))
        goto fail;
]=] [=[
    init_list_head(&rt->job_list);

    /* rccfrg: ключи хешей — до первого атома; нет случайных байт — нет рантайма (cmake/PatchQuickJS.cmake,
       правка 22). */
    if (js__random_bytes(random, sizeof(random)))
        goto fail;
    // the constants make for good multipliers when the bytes are not random
    rt->shape_hash_mul[0] = (random[0] ^ 0x9E3779B97F4A7C15) | 1;
    rt->shape_hash_mul[1] = (random[1] ^ 0xC2B2AE3D27D4EB4F) | 1;
    rt->prop_hash_seed = random[2] & 0x7FFFFFFF;
    memcpy(rt->hash_key, &random[3], sizeof(rt->hash_key));

    if (JS_InitAtoms(rt))
        goto fail;
]=])

    # 23. Хеш строк — с ключом, — перенос коммита 9e26de6 из master QuickJS-ng (17.11.2026, «Use a keyed hash for
    # strings»; в выпуске 0.18.0 его нет). Хеш строки был h = h * 263 + c по символам — линейный: строки с одним
    # хешем вычисляются заранее (три блока по два символа U+7F00 + d, U+8000 - 263·d — шесть символов, все с одним
    # хешем). Таблица атомов становилась списком: разбор JSON объекта с такими ключами — квадратичный и без
    # проверки времени. Хватает данных плагина в сохранении: storage.get объекта с 65 536 такими ключами — 14 с на
    # одном вызове (1,5 МБ), а сохранение — до 64 МБ; код плагина и формулы — так же через JSON.parse (тест «Данные
    # плагина в сохранении: ключи с одним хешем строки…» в engine/script/tests/script_tests.cpp). Теперь — хеш
    # wyhash с ключом рантайма (правка 22) для атомов и для строк и BigInt — ключей Map и Set; 16-битная строка без
    # символов больше 255 хешируется как 8-битная: у равных строк хеш один (тест «Хеш строк с ключом: равные
    # строки…»). Не перенесены хеш с ключом для ключей Map и Set из чисел и объектов (c8b37fa) — данные в Map и Set
    # движок не кладёт, а их код проверяет время на каждом шаге, — и хеш «верёвки» (длинной склейки строк) как
    # целой строки (4441fba) — ошибка соответствия стандарту, не памяти и не времени. В выпуске с этим исправлением
    # заменяемого текста нет — настройка остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "хеш строк с ключом" [=[
/* XXX: could use faster version ? */
static inline uint32_t hash_string8(const uint8_t *str, size_t len, uint32_t h)
{
    size_t i;

    for(i = 0; i < len; i++)
        h = h * 263 + str[i];
    return h ^ hash32(len);
}

static inline uint32_t hash_string16(const uint16_t *str,
                                     size_t len, uint32_t h)
{
    size_t i;

    for(i = 0; i < len; i++)
        h = h * 263 + str[i];
    return h ^ hash32(len);
}

static uint32_t hash_string(JSString *str, uint32_t h)
{
    if (str->is_wide_char)
        h = hash_string16(str16(str), str->len, h);
    else
        h = hash_string8(str8(str), str->len, h);
    return h;
}

static uint32_t hash_string_rope(JSValueConst val, uint32_t h)
{
    if (JS_VALUE_GET_TAG(val) == JS_TAG_STRING) {
        return hash_string(JS_VALUE_GET_STRING(val), h);
    } else {
        JSStringRope *r = JS_VALUE_GET_STRING_ROPE(val);
        h = hash_string_rope(r->left, h);
        return hash_string_rope(r->right, h);
    }
}
]=] [=[
/* rccfrg: хеш строк — с ключом рантайма (cmake/PatchQuickJS.cmake, правка 23). */
// in the seed of the hash of a string that has a character above 255
#define JS_HASH_SEED_WIDE 0x100

// The string hash is keyed, so that a script cannot compute strings that
// end up in the same bucket of a hash table. |h| keeps apart the hashes of
// equal strings of different kinds.
static inline uint32_t hash_string8(JSRuntime *rt, const uint8_t *str,
                                    size_t len, uint32_t h)
{
    return wyhash(rt->hash_key, h, str, len);
}

// hashes |len| characters that all fit in 8 bits as hash_string8() would
static void hash_string16_narrow(WyHash *s, const uint16_t *str, size_t len)
{
    uint8_t buf[64];
    size_t i, n;

    while (len > 0) {
        n = len < sizeof(buf) ? len : sizeof(buf);
        for (i = 0; i < n; i++)
            buf[i] = str[i];
        wyhash_update(s, buf, n);
        str += n;
        len -= n;
    }
}

// equal strings must have equal hashes, whether they are stored with 8 or
// with 16 bits per character
static inline uint32_t hash_string16(JSRuntime *rt, const uint16_t *str,
                                     size_t len, uint32_t h)
{
    uint32_t c;
    WyHash s;
    size_t i;

    c = 0;
    for (i = 0; i < len; i++)
        c |= str[i];
    if (c > 0xFF) {
        // no 8-bit string is equal to this one
        return wyhash(rt->hash_key, h | JS_HASH_SEED_WIDE,
                      str, len * sizeof(*str));
    }
    wyhash_init(&s, rt->hash_key, h, len);
    hash_string16_narrow(&s, str, len);
    return wyhash_fini(&s);
}

static uint32_t hash_string(JSRuntime *rt, JSString *str, uint32_t h)
{
    if (str->is_wide_char)
        h = hash_string16(rt, str16(str), str->len, h);
    else
        h = hash_string8(rt, str8(str), str->len, h);
    return h;
}

static uint32_t hash_string_rope(JSRuntime *rt, JSValueConst val, uint32_t h)
{
    if (JS_VALUE_GET_TAG(val) == JS_TAG_STRING) {
        return hash_string(rt, JS_VALUE_GET_STRING(val), h);
    } else {
        JSStringRope *r = JS_VALUE_GET_STRING_ROPE(val);
        h = hash_string_rope(rt, r->left, h);
        return hash_string_rope(rt, r->right, h);
    }
}
]=])
    rccfrg_quickjs_replace(text "хеш строк с ключом (новый атом)" [=[
        h = hash_string(str, atom_type);
]=] [=[
        h = hash_string(rt, str, atom_type); /* rccfrg: правка 23 */
]=])
    rccfrg_quickjs_replace(text "хеш строк с ключом (поиск атома)" [=[
    h = hash_string8((const uint8_t *)str, len, JS_ATOM_TYPE_STRING);
]=] [=[
    h = hash_string8(rt, (const uint8_t *)str, len, JS_ATOM_TYPE_STRING); /* rccfrg: правка 23 */
]=])
    rccfrg_quickjs_replace(text "хеш строк с ключом (ключи Map и Set)" [=[
    case JS_TAG_STRING:
        h = hash_string(JS_VALUE_GET_STRING(key), 0);
        break;
    case JS_TAG_STRING_ROPE:
        h = hash_string_rope(key, 0);
        break;
]=] [=[
    case JS_TAG_STRING: /* rccfrg: правка 23 */
        h = hash_string(ctx->rt, JS_VALUE_GET_STRING(key), 0);
        break;
    case JS_TAG_STRING_ROPE:
        h = hash_string_rope(ctx->rt, key, 0);
        break;
]=])
    rccfrg_quickjs_replace(text "хеш строк с ключом (ключи Map и Set — BigInt)" [=[
        h = hash_string8((void *)r->tab, r->len * sizeof(*r->tab), 0);
]=] [=[
        h = hash_string8(ctx->rt, (void *)r->tab, /* rccfrg: правка 23 */
                         r->len * sizeof(*r->tab), 0);
]=])

    # 24. Хеш формы объекта — с секретными множителями, — перенос коммита 973e1de из master QuickJS-ng (18.11.2026, «Use
    # secret multipliers in the hash of shapes»; в выпуске 0.18.0 его нет). Хеш формы — хеш прототипа и шаг на каждое
    # свойство, hash32(hash32(h + atom) + flags), — линейный: свойство может отменить вклад предыдущего, и объекты
    # {[i]: 0, [k & 0x7FFFFFFF]: 0} с k = 0xDEADBEEF - i·0x61C88647² (k ≥ 2³¹) все попадают в одну корзину таблицы форм
    # рантайма. Разбор JSON массива таких объектов — квадратичный и без проверки времени: storage.get 40 000 объектов из
    # сохранения (1 МБ) — 10 с на одном вызове; код плагина и формулы — так же (тест «Данные плагина в сохранении:
    # объекты с одним хешем формы…» в engine/script/tests/script_tests.cpp). Теперь шаг — два 64-битных умножения на
    # нечётные числа из ключей рантайма (правка 22) со сдвигом между ними; хеш прототипа — прежний. В выпуске с этим
    # исправлением заменяемого текста нет — настройка остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "хеш формы с секретными множителями" [=[
static uint32_t shape_hash(uint32_t h, uint32_t val)
{
    return hash32(h + val);
}
]=] [=[
/* rccfrg: шаг хеша формы — с секретными множителями (cmake/PatchQuickJS.cmake, правка 24). */
// The hash of a shape is the hash of its prototype followed by one step
// per property. Scripts choose the properties, so the step multiplies by
// numbers that they do not know: they cannot compute properties that end
// up in the same bucket, or a property that undoes what an earlier one
// did to the hash.
static uint32_t shape_hash(JSRuntime *rt, uint32_t h, JSAtom atom,
                           int prop_flags)
{
    uint64_t x;

    x = atom | (uint64_t)h << 32;
    x *= rt->shape_hash_mul[0];
    x ^= x >> 32;
    x += prop_flags;
    x *= rt->shape_hash_mul[1];
    return x >> 32;
}
]=])
    rccfrg_quickjs_replace(text "хеш формы с секретными множителями (прототип)" [=[
    h = shape_hash(1, (uintptr_t)proto);
    if (sizeof(proto) > 4)
        h = shape_hash(h, (uint64_t)(uintptr_t)proto >> 32);
]=] [=[
    h = hash32(1 + (uintptr_t)proto); /* rccfrg: правка 24 */
    if (sizeof(proto) > 4)
        h = hash32(h + ((uint64_t)(uintptr_t)proto >> 32));
]=])
    rccfrg_quickjs_replace(text "хеш формы с секретными множителями (новое свойство)" [=[
        new_shape_hash = shape_hash(shape_hash(sh->hash, atom), prop_flags);
]=] [=[
        new_shape_hash = shape_hash(rt, sh->hash, atom, prop_flags); /* rccfrg: правка 24 */
]=])
    rccfrg_quickjs_replace(text "хеш формы с секретными множителями (поиск формы)" [=[
    h = sh->hash;
    h = shape_hash(h, atom);
    h = shape_hash(h, prop_flags);
]=] [=[
    h = shape_hash(rt, sh->hash, atom, prop_flags); /* rccfrg: правка 24 */
]=])

    # 25. Хеш таблицы свойств формы — с зерном, — перенос коммита 2bcaace из master QuickJS-ng (18.11.2026, «Seed
    # the hash of the property tables of shapes»; в выпуске 0.18.0 его нет). Корзина свойства в хеш-таблице его
    # формы — старшие биты atom·константа, а целые числа меньше 2³¹ — сами себе атомы: целые, которые попадают в
    # одну корзину таблицы данного размера, вычисляются заранее (32 769 на таблицу в 65 536 корзин). Каждое
    # свойство, которое добавляет разбор JSON, сначала ищется в этой корзине — объект с такими ключами разбирается
    # квадратично и без проверки времени, и массив таких объектов умножает время: storage.get восьми копий из
    # сохранения (3,8 МБ) — 11 с на одном вызове; код плагина и формулы — так же (тест «Данные плагина в
    # сохранении: целые ключи с одной корзиной…» в engine/script/tests/script_tests.cpp). Теперь атом перед
    # умножением — xor с 31 случайным битом рантайма (правка 22); копия зерна — в форме, в бывшем выравнивании:
    # поиску свойства рантайм не под рукой. В выпуске с этим исправлением заменяемого текста нет — настройка
    # остановится, и правку тогда нужно убрать.
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (форма)" [=[
    uint8_t is_hashed;
    uint32_t hash; /* current hash value */
]=] [=[
    /* rccfrg: правка 25 */
    uint32_t is_hashed : 1;
    // copy of JSRuntime.prop_hash_seed; a lookup has no runtime at hand
    uint32_t prop_hash_seed : 31;
    uint32_t hash; /* current hash value */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (хеш атома)" [=[
static uintptr_t hash_atom(JSAtom atom, uintptr_t mask)
{
    int shift = 1 + clz_uintptr(mask+1);
    return hash_uintptr(atom) >> shift;
}
]=] [=[
/* rccfrg: корзина свойства — с зерном рантайма (cmake/PatchQuickJS.cmake, правка 25). */
// Scripts choose the atoms: integers below 2**31 are atoms as they are.
// Without |seed|, the integers that share a bucket in a table of a given
// size can be computed ahead of time.
static uintptr_t hash_atom(JSAtom atom, uintptr_t mask, uint32_t seed)
{
    int shift = 1 + clz_uintptr(mask+1);
    return hash_uintptr(atom ^ seed) >> shift;
}
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (новая форма)" [=[
    sh->is_hashed = false;
    return sh;
}
]=] [=[
    sh->is_hashed = false;
    sh->prop_hash_seed = rt->prop_hash_seed; /* rccfrg: правка 25 */
    return sh;
}
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (новый размер)" [=[
                h = hash_atom(pr->atom, new_hash_mask);
]=] [=[
                h = hash_atom(pr->atom, new_hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (сжатие)" [=[
            h = hash_atom(old_pr->atom, new_hash_mask);
]=] [=[
            h = hash_atom(old_pr->atom, new_hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (новое свойство)" [=[
    h = hash_atom(atom, hash_mask);
]=] [=[
    h = hash_atom(atom, hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (find_own_property1)" [=[
static inline JSShapeProperty *find_own_property1(JSObject *p, JSAtom atom)
{
    JSShape *sh;
    JSShapeProperty *pr, *prop;
    intptr_t h;
    sh = p->shape;
    h = hash_atom(atom, sh->prop_hash_mask);
]=] [=[
static inline JSShapeProperty *find_own_property1(JSObject *p, JSAtom atom)
{
    JSShape *sh;
    JSShapeProperty *pr, *prop;
    intptr_t h;
    sh = p->shape;
    h = hash_atom(atom, sh->prop_hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (find_own_property)" [=[
                                                 JSAtom atom)
{
    JSShape *sh;
    JSShapeProperty *pr, *prop;
    intptr_t h;
    sh = p->shape;
    h = hash_atom(atom, sh->prop_hash_mask);
]=] [=[
                                                 JSAtom atom)
{
    JSShape *sh;
    JSShapeProperty *pr, *prop;
    intptr_t h;
    sh = p->shape;
    h = hash_atom(atom, sh->prop_hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])
    rccfrg_quickjs_replace(text "хеш таблицы свойств с зерном (удаление)" [=[
    h1 = hash_atom(atom, sh->prop_hash_mask);
]=] [=[
    h1 = hash_atom(atom, sh->prop_hash_mask, sh->prop_hash_seed); /* rccfrg: правка 25 */
]=])

    # 26. Метка, байт-код или место в пуле констант, которым не хватило памяти при разборе, — ошибка компиляции, а
    # не запись за границей массива. Своя правка: в master QuickJS-ng (a36054a, 01.12.2026) этого исправления нет.
    # Разбор QuickJS-ng нехватку памяти почти не проверяет: исключение о ней — в среде, у байт-кода — отметка
    # ошибки, а разбор идёт дальше. Массивы меток, байт-кода и констант функции растут в полтора раза — у функции с
    # десятками тысяч меток это сотни килобайт, — и памяти не хватает на них, когда на остальное ещё хватает:
    # - new_label() возвращает -1. Его понимают emit_label (пропускает) и emit_goto (заводит новую метку), а четыре
    #   места — нет: параметр или цель присваивания с деструктуризацией (js_parse_destructuring_element) уменьшал
    #   счётчик ссылок метки -1, перенос кода шага в for и for…in/of сдвигал метки начиная с -1, default в switch
    #   ставил адрес метке -1 — запись перед началом массива меток (heap-buffer-overflow под ASan, без санитайзеров
    #   — порча кучи: munmap_chunk(): invalid pointer, abort);
    # - конструктор класса, отметка закрытых членов класса (brand) и default в switch дописывают в байт-код по
    #   месту, запомненному до записи, а записи могло не быть — запись за концом байт-кода;
    # - функция с отметкой ошибки у байт-кода компилировалась дальше: команда без операндов (resolve_variables читал
    #   за концом байт-кода), переход на метку без адреса (её завёл emit_goto вместо -1);
    # - вложенной функции не досталось места в пуле констант (cpool_add) — номер -1: assert в js_create_function, а
    #   без assert — запись перед массивом констант.
    # Формуле хватает её 4 МБ (eval функции с 40 000 параметров []), плагину — того же eval, когда память плагинов
    # почти кончилась (тесты «Метка или область, которой не хватило памяти…» в engine/script/tests/script_tests.cpp
    # и expression_tests.cpp). Теперь эти места кончают разбор ошибкой, а js_create_function не компилирует функцию
    # с отметкой ошибки у байт-кода (как resolve_variables и resolve_labels — свой байт-код) и без места в пуле
    # констант. Когда в выпуске QuickJS-ng эти места изменятся, настройка остановится: правку тогда нужно сверить
    # с исправлением выпуска.
    rccfrg_quickjs_replace(text "метка без памяти (деструктуризация)" [=[
    label_parse = new_label(s);
    label_assign = new_label(s);
]=] [=[
    label_parse = new_label(s);
    label_assign = new_label(s);
    /* rccfrg: метке не хватило памяти — ошибка в среде (cmake/PatchQuickJS.cmake, правка 26). */
    if (label_parse < 0 || label_assign < 0)
        return -1;
]=])
    rccfrg_quickjs_replace(text "метка без памяти (for…in/of)" [=[
    block_scope_level = fd->scope_level;
    label_cont = new_label(s);
    label_body = new_label(s);
    label_break = new_label(s);
    label_next = new_label(s);
]=] [=[
    block_scope_level = fd->scope_level;
    label_cont = new_label(s);
    label_body = new_label(s);
    label_break = new_label(s);
    label_next = new_label(s);
    /* rccfrg: метке не хватило памяти — ошибка в среде (cmake/PatchQuickJS.cmake, правка 26). */
    if (label_cont < 0 || label_body < 0 || label_break < 0 || label_next < 0)
        return -1;
]=])
    rccfrg_quickjs_replace(text "метка без памяти (for)" [=[
            label_test = new_label(s);
            label_cont = new_label(s);
            label_body = new_label(s);
            label_break = new_label(s);
]=] [=[
            label_test = new_label(s);
            label_cont = new_label(s);
            label_body = new_label(s);
            label_break = new_label(s);
            /* rccfrg: метке не хватило памяти — ошибка в среде (cmake/PatchQuickJS.cmake, правка 26). */
            if (label_test < 0 || label_cont < 0 || label_body < 0 || label_break < 0)
                goto fail;
]=])
    rccfrg_quickjs_replace(text "метка без памяти (default в switch)" [=[
            if (default_label_pos >= 0) {
                /* Ugly patch for the `default` label, shameful and risky */
]=] [=[
            if (default_label_pos >= 0) {
                /* rccfrg: метке или байт-коду не хватило памяти — ошибка в среде (cmake/PatchQuickJS.cmake,
                   правка 26). */
                if (label_case < 0 || dbuf_error(&s->cur_func->byte_code))
                    goto fail;
                /* Ugly patch for the `default` label, shameful and risky */
]=])
    rccfrg_quickjs_replace(text "байт-код без памяти (конструктор класса)" [=[
    /* patch the constant pool index for the constructor */
    put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);
]=] [=[
    /* rccfrg: байт-коду не хватило памяти — места для номера в нём может не быть (cmake/PatchQuickJS.cmake,
       правка 26). */
    if (dbuf_error(&fd->byte_code))
        goto fail;
    /* patch the constant pool index for the constructor */
    put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);
]=])
    rccfrg_quickjs_replace(text "байт-код без памяти (brand класса)" [=[
            /* patch the start of the function to enable the
               OP_add_brand_instance code */
            cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;
]=] [=[
            /* rccfrg: байт-коду не хватило памяти — команды на этом месте может не быть
               (cmake/PatchQuickJS.cmake, правка 26). */
            if (dbuf_error(&cf->fields_init_fd->byte_code))
                goto fail;
            /* patch the start of the function to enable the
               OP_add_brand_instance code */
            cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;
]=])
    rccfrg_quickjs_replace(text "метка без памяти (байт-код с отметкой ошибки)" [=[
    int closure_var_offset, vardefs_offset;

    /* recompute scope linkage */
]=] [=[
    int closure_var_offset, vardefs_offset;

    /* rccfrg: байт-коду или метке не хватило памяти при разборе — в байт-коде обрезанная команда или переход на
       метку без адреса (cmake/PatchQuickJS.cmake, правка 26). */
    if (dbuf_error(&fd->byte_code)) {
        JS_ThrowOutOfMemory(ctx);
        goto fail;
    }

    /* recompute scope linkage */
]=])
    rccfrg_quickjs_replace(text "константа без памяти (вложенная функция)" [=[
        /* save it in the constant pool */
        assert(cpool_idx >= 0);
        fd->cpool[cpool_idx] = func_obj;
]=] [=[
        /* save it in the constant pool */
        /* rccfrg: месту в пуле констант не хватило памяти при разборе (cmake/PatchQuickJS.cmake, правка 26). */
        if (cpool_idx < 0) {
            JS_FreeValue(ctx, func_obj);
            JS_ThrowOutOfMemory(ctx);
            goto fail;
        }
        fd->cpool[cpool_idx] = func_obj;
]=])

    # 27. Область, которой не хватило памяти, — ошибка разбора, а не закрытие чужой области. Своя правка: в master
    # QuickJS-ng (a36054a, 01.12.2026) этого исправления нет. push_scope() при нехватке памяти — массив областей
    # функции растёт в полтора раза — возвращает -1 (исключение — в среде) и области не открывает, а одиннадцать
    # мест разбора тела функции — блок, if, for, for…in/of, switch, catch (переменная и блок), with, класс (две
    # области) и его статический блок — результат не проверяли и потом закрывали область, которой не открыли:
    # текущей становилась внешняя, а за последней — -1. Дальше разбор читал и писал области перед началом массива
    # (heap-buffer-overflow под ASan в pop_scope и в for, SEGV в has_with_scope). Хватает функции с тысячами
    # блоков, когда память кончается на росте массива областей: формуле — в её 4 МБ, плагину — когда память
    # плагинов почти кончилась (тесты «Метка или область, которой не хватило памяти…» в
    # engine/script/tests/script_tests.cpp и expression_tests.cpp). Теперь эти места кончают разбор ошибкой.
    # Области в начале функции (параметры, тело, конструктор по умолчанию, код eval) помещаются в def_scope_array
    # описания функции и памяти не просят. Когда в выпуске QuickJS-ng эти места изменятся, настройка
    # остановится: правку тогда нужно сверить с исправлением выпуска.
    rccfrg_quickjs_replace(text "область без памяти (класс)" [=[
    push_scope(s);

    if (s->token.val == TOK_EXTENDS) {
]=] [=[
    if (push_scope(s) < 0) /* rccfrg: правка 27 */
        goto fail;

    if (s->token.val == TOK_EXTENDS) {
]=])
    rccfrg_quickjs_replace(text "область без памяти (закрытые поля класса)" [=[
    /* this scope contains the private fields */
    push_scope(s);
]=] [=[
    /* this scope contains the private fields */
    if (push_scope(s) < 0) /* rccfrg: правка 27 */
        goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (статический блок класса)" [=[
                // stack is now: fclosure
                push_scope(s);
]=] [=[
                // stack is now: fclosure
                if (push_scope(s) < 0) /* rccfrg: правка 27 */
                    goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (блок)" [=[
        push_scope(s);
        scope_level = fd->scope_level;
]=] [=[
        if (push_scope(s) < 0) /* rccfrg: правка 27 */
            return -1;
        scope_level = fd->scope_level;
]=])
    rccfrg_quickjs_replace(text "область без памяти (for…in/of)" [=[
       semantics in `for (i of o) a.push(function(){return i})` */
    push_scope(s);
]=] [=[
       semantics in `for (i of o) a.push(function(){return i})` */
    if (push_scope(s) < 0) /* rccfrg: правка 27 */
        return -1;
]=])
    rccfrg_quickjs_replace(text "область без памяти (if)" [=[
            /* create a new scope for `let f;if(1) function f(){}` */
            push_scope(s);
]=] [=[
            /* create a new scope for `let f;if(1) function f(){}` */
            if (push_scope(s) < 0) /* rccfrg: правка 27 */
                goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (for)" [=[
               test and increment expressions */
            push_scope(s);
]=] [=[
               test and increment expressions */
            if (push_scope(s) < 0) /* rccfrg: правка 27 */
                goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (switch)" [=[
            push_scope(s);
            label_break = new_label(s);
]=] [=[
            if (push_scope(s) < 0) /* rccfrg: правка 27 */
                goto fail;
            label_break = new_label(s);
]=])
    rccfrg_quickjs_replace(text "область без памяти (переменная catch)" [=[
                push_scope(s);  /* catch variable */
]=] [=[
                if (push_scope(s) < 0)  /* catch variable; rccfrg: правка 27 */
                    goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (блок catch)" [=[
                push_scope(s);  /* catch block */
]=] [=[
                if (push_scope(s) < 0)  /* catch block; rccfrg: правка 27 */
                    goto fail;
]=])
    rccfrg_quickjs_replace(text "область без памяти (with)" [=[
            push_scope(s);
            with_idx = define_var(s, s->cur_func, JS_ATOM__with_,
]=] [=[
            if (push_scope(s) < 0) /* rccfrg: правка 27 */
                goto fail;
            with_idx = define_var(s, s->cur_func, JS_ATOM__with_,
]=])

    # 28. Байт-код, которому не хватило памяти, — без записей после ошибки. Своя правка: в master QuickJS-ng
    # (a36054a, 01.12.2026) этого исправления нет. DynBuf (байт-код при разборе и в resolve_variables и
    # resolve_labels) при нехватке памяти ставит отметку ошибки и запись не делает, а следующую запись, которой
    # хватает уже выделенного места, делает: команда, у которой не записался операнд, получала чужие байты. Разбор
    # после нехватки памяти идёт дальше (правка 29 останавливает его лишь на следующем токене), и такой байт-код
    # потом читали — освобождение описания функции (free_bytecode_atoms освобождал атомы по чужим байтам: SEGV в
    # __JS_FreeAtom), resolve_variables и resolve_labels. Теперь после ошибки DynBuf в quickjs.c не пишет ничего:
    # в нём — записи до нехватки памяти, и последняя команда может быть только обрезанной, а это free_bytecode_atoms
    # проверяет. И resolve_labels, когда его байт-коду не хватило памяти, не дописывает смещения переходов вперёд
    # (место смещения считалось от конца байт-кода, и смещение ложилось на атом команды перед ним — освобождение
    # чужого атома) и не сокращает переходы (их адреса могли остаться за концом байт-кода: memmove с отрицательной
    # длиной); ошибку вернёт проверка в его конце. Тесты — те же, что у правок 26 и 27 (with — у этой правки).
    # Когда в выпуске QuickJS-ng эти места изменятся, настройка остановится: правку тогда нужно сверить с
    # исправлением выпуска.
    rccfrg_quickjs_replace(text "DynBuf: после ошибки — ни байта" [=[
#include "libregexp.h"
#include "dtoa.h"
]=] [=[
#include "libregexp.h"
#include "dtoa.h"

/* rccfrg: в DynBuf после ошибки (нехватки памяти) — ни байта; иначе следующая запись, которой хватает места,
   ложится на место той, которой не хватило (cmake/PatchQuickJS.cmake, правка 28). */
static inline int rccfrg_dbuf_claim(DynBuf *s, size_t len)
{
    return s->error ? -1 : dbuf_claim(s, len);
}
static inline int rccfrg_dbuf_put(DynBuf *s, const void *data, size_t len)
{
    return s->error ? -1 : dbuf_put(s, data, len);
}
static inline int rccfrg_dbuf_putc(DynBuf *s, uint8_t val)
{
    return s->error ? -1 : dbuf_putc(s, val);
}
static inline int rccfrg_dbuf_put_u16(DynBuf *s, uint16_t val)
{
    return s->error ? -1 : dbuf_put_u16(s, val);
}
static inline int rccfrg_dbuf_put_u32(DynBuf *s, uint32_t val)
{
    return s->error ? -1 : dbuf_put_u32(s, val);
}
#define dbuf_claim rccfrg_dbuf_claim
#define dbuf_put rccfrg_dbuf_put
#define dbuf_putc rccfrg_dbuf_putc
#define dbuf_put_u16 rccfrg_dbuf_put_u16
#define dbuf_put_u32 rccfrg_dbuf_put_u32
]=])
    rccfrg_quickjs_replace(text "DynBuf: после ошибки — адреса переходов вперёд не дописываются" [=[
                    re_next = re->next;
                    switch (re->size) {
]=] [=[
                    re_next = re->next;
                    /* rccfrg: байт-коду не хватило памяти — адреса для смещения могло и не быть: оно легло бы
                       на команды перед ним (cmake/PatchQuickJS.cmake, правка 28). */
                    if (dbuf_error(&bc_out))
                        re->size = 0;
                    switch (re->size) {
]=])
    rccfrg_quickjs_replace(text "DynBuf: после ошибки — переходы не сокращаются" [=[
    /* more jump optimizations */
    patch_offsets = 0;
]=] [=[
    /* rccfrg: байт-коду не хватило памяти — адреса переходов могли остаться за его концом; ошибку вернёт проверка
       ниже (cmake/PatchQuickJS.cmake, правка 28). */
    if (dbuf_error(&bc_out))
        s->jump_count = 0;
    /* more jump optimizations */
    patch_offsets = 0;
]=])

    # 29. Нехватка памяти при разборе останавливает разбор. Своя правка: в master QuickJS-ng (a36054a, 01.12.2026)
    # этого нет. Разбор QuickJS-ng ответ функций, которые просят память, почти не проверяет: исключение о нехватке
    # памяти — в среде, а разбор идёт дальше с тем, что не создалось, — меткой и местом в пуле констант -1,
    # неоткрытой областью, недописанным байт-кодом (правки 26–28 — места, где это ломало память в пробах), и
    # функция, разобранная до конца, компилировалась. Вызовов, чей отказ разбор не проверяет (emit_*, new_label,
    # cpool_add, add_var…), в нём сотни, и правки 26–28 закрывают лишь найденные места. Теперь рантайм считает
    # нехватки памяти (JS_ThrowOutOfMemory), разбор запоминает счёт в начале, а next_token, когда счёт изменился,
    # кончает разбор ошибкой (исключение о нехватке памяти — в среде): после нехватки памяти разбор идёт лишь до
    # следующего токена. А функция, при разборе которой памяти не хватило, не компилируется, даже если разбор дошёл
    # до конца. Это второй слой: без правок 26 и 27 тесты «Метка или область, которой не хватило памяти…» с этой
    # правкой проходят, а без неё падают и без правки 27, и без мест правки 26, до которых тесты достают
    # (деструктуризация, default в switch, конструктор класса, отметка ошибки у байт-кода). Когда в выпуске
    # QuickJS-ng эти места изменятся, настройка остановится: правку тогда нужно сверить с исправлением выпуска.
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (счёт в рантайме)" [=[
    /* true if inside an out of memory error, to avoid recursing */
    bool in_out_of_memory;
]=] [=[
    /* true if inside an out of memory error, to avoid recursing */
    bool in_out_of_memory;
    /* rccfrg: сколько раз не хватило памяти (JS_ThrowOutOfMemory) — разбор останавливается на следующем токене
       (cmake/PatchQuickJS.cmake, правка 29) */
    uint32_t rccfrg_out_of_memory_count;
]=])
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (счёт)" [=[
JSValue JS_ThrowOutOfMemory(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
]=] [=[
JSValue JS_ThrowOutOfMemory(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    rt->rccfrg_out_of_memory_count++; /* rccfrg: правка 29 */
]=])
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (счёт в начале разбора)" [=[
    bool allow_html_comments;
} JSParseState;
]=] [=[
    bool allow_html_comments;
    /* rccfrg: счёт нехваток памяти рантайма в начале разбора (cmake/PatchQuickJS.cmake, правка 29) */
    uint32_t rccfrg_out_of_memory_count;
} JSParseState;

/* rccfrg: при разборе не хватило памяти — разбор кончается ошибкой (cmake/PatchQuickJS.cmake, правка 29). */
static inline bool rccfrg_parse_out_of_memory(const JSParseState *s)
{
    return s->ctx->rt->rccfrg_out_of_memory_count != s->rccfrg_out_of_memory_count;
}
]=])
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (начало разбора)" [=[
    s->eol = s->buf_ptr;
    s->token.val = ' ';
]=] [=[
    s->eol = s->buf_ptr;
    s->rccfrg_out_of_memory_count = ctx->rt->rccfrg_out_of_memory_count; /* rccfrg: правка 29 */
    s->token.val = ' ';
]=])
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (следующий токен)" [=[
    bool ident_has_escape;
    JSAtom atom;

    if (js_check_stack_overflow(s->ctx->rt, 1000)) {
]=] [=[
    bool ident_has_escape;
    JSAtom atom;

    if (rccfrg_parse_out_of_memory(s)) /* rccfrg: правка 29 */
        return -1;
    if (js_check_stack_overflow(s->ctx->rt, 1000)) {
]=])
    rccfrg_quickjs_replace(text "нехватка памяти при разборе (конец разбора)" [=[
    err = js_parse_program(s);
    if (err) {
]=] [=[
    err = js_parse_program(s);
    if (err || rccfrg_parse_out_of_memory(s)) { /* rccfrg: правка 29 */
]=])

    # 30. Переменная замыкания кода eval, которой не хватило памяти, — ошибка компиляции, а не чтение перед
    # массивом. Своя правка: в master QuickJS-ng (a36054a, 01.12.2026) этого исправления нет. Разбор имён
    # (resolve_scope_var) для имени из замыкания прямого eval или модуля (переменные модуля — тоже его замыкание)
    # заводит вложенной функции переменную замыкания (get_closure_var) и сразу читает её признаки
    # (s->closure_var[idx]), а когда на неё не хватило памяти, номер — -1: чтение перед массивом переменных
    # замыкания, у функции без них — по нулевому указателю (SEGV; под UBSan — сдвиг нулевого указателя). Отметку
    # ошибки (правка 16) js_create_function проверяет лишь после разбора имён. Соседние места номер проверяют
    # (закрытые поля класса — resolve_scope_private_field1, переменные родительских функций) или только пишут его в
    # байт-код, который из-за отметки ошибки не компилируется. Хватает формулы (её 4 МБ: буфер почти на всю память
    # и прямой eval функции, которая читает переменные снаружи) и плагина (тот же eval, когда память плагинов почти
    # кончилась): тесты «Нехватка памяти при компиляции кода eval…» в engine/script/tests/script_tests.cpp и
    # «Формула: нехватка памяти при компиляции кода eval…» в expression_tests.cpp. Теперь имя без номера дальше не
    # разбирается: исключение о нехватке памяти — в среде, отметка ошибки — у функции, и js_create_function
    # кончается ошибкой. Когда в выпуске QuickJS-ng это место изменится, настройка остановится: правку тогда нужно
    # сверить с исправлением выпуска.
    rccfrg_quickjs_replace(text "переменная замыкания кода eval без памяти" [=[
                } else {
                    idx = idx1;
                }
                goto has_idx;
]=] [=[
                } else {
                    idx = idx1;
                }
                /* rccfrg: переменной замыкания не хватило памяти — исключение в среде, отметка ошибки у функции
                   (cmake/PatchQuickJS.cmake, правка 30). */
                if (idx < 0)
                    goto done;
                goto has_idx;
]=])

    # 31. Константа, которой не хватило места в пуле констант, — без лишней ссылки. Своя правка: в master QuickJS-ng
    # (a36054a, 01.12.2026) этого исправления нет. emit_push_const отдаёт пулу констант (cpool_add) свою копию
    # ссылки на значение, а cpool_add, когда пулу не хватило памяти на рост, её не забирает — ссылка оставалась
    # навсегда. Объект шаблона с тегом (tag`…`) — массив, и JS_FreeRuntime при перезапуске плагинов (горячая
    # перезагрузка в редакторе) и выходе падал на assert: список объектов не пуст (отладочная сборка — проверка игры
    # в редакторе); строка регулярного выражения — утечка (LeakSanitizer). Хватает того же, что правке 30, —
    # шаблона с тегом или регулярного выражения в коде eval (те же тесты). Теперь при неудаче копия ссылки
    # освобождается. cpool_add помечен: если выпуск QuickJS-ng изменит его отказ (например, станет освобождать
    # значение сам), настройка остановится, как и тогда, когда изменится место в emit_push_const, — правку тогда
    # нужно сверить с исправлением выпуска.
    rccfrg_quickjs_replace(text "константа без места: cpool_add не забирает значение" [=[
    if (js_resize_array(s->ctx, (void *)&fd->cpool, sizeof(fd->cpool[0]),
                        &fd->cpool_size, fd->cpool_count + 1))
        return -1;
    fd->cpool[fd->cpool_count++] = val;
]=] [=[
    if (js_resize_array(s->ctx, (void *)&fd->cpool, sizeof(fd->cpool[0]),
                        &fd->cpool_size, fd->cpool_count + 1))
        return -1; /* rccfrg: val не забран — его освобождает вызывающий (правка 31) */
    fd->cpool[fd->cpool_count++] = val;
]=])
    rccfrg_quickjs_replace(text "константа без места: ссылка освобождается" [=[
    idx = cpool_add(s, js_dup(val));
    if (idx < 0)
        return -1;
]=] [=[
    idx = cpool_add(s, js_dup(val));
    if (idx < 0) {
        /* rccfrg: cpool_add без места копию ссылки не забрал (cmake/PatchQuickJS.cmake, правка 31). */
        JS_FreeValue(s->ctx, val);
        return -1;
    }
]=])

    file(WRITE "${output}.new" "${text}")
    file(COPY_FILE "${output}.new" "${output}" ONLY_IF_DIFFERENT)
    file(REMOVE "${output}.new")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
endfunction()
