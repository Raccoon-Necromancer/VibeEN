# Правки QuickJS-ng для лимита времени вызова плагина (engine/script/src/script_engine.cpp) и перенос
# исправлений из master QuickJS-ng, которых нет в выпуске (правки 5–12).
#
# Исходники в _deps не меняются: их папку делят сборки и рабочие копии (FETCHCONTENT_SOURCE_DIR_QUICKJS), а
# архив исходников — тот же, что у QuickJS-ng. Исправленный quickjs.c пишется в папку сборки (только если
# текст изменился — иначе всё пересобиралось бы при каждой настройке), собирается он, а заголовки
# по-прежнему берутся из _deps. Так собирают все платформы: Linux, Windows (MSVC) и Android (тот же CMake из
# Gradle).
#
# Каждая правка — замена куска текста, который в исходнике должен найтись ровно один раз. Новая версия
# QuickJS-ng с другим текстом останавливает настройку: правки нужно пересмотреть (может, они уже не нужны).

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

    # 3. Обработчик прерывания — раз в 100 проверок, а не в 10 000. С встроенной операцией, которая сама время не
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
    # лишь __has_feature(address_sanitizer) — и обращение к освобождённому мелкому блоку (правки 5–11) сборка с
    # санитайзерами видела, только если оно ломало что-то ещё (assert QuickJS, UBSan). На обычные сборки правка не
    # влияет.
    rccfrg_quickjs_replace(text "санитайзер Clang: без распределителя мелких блоков" [=[
#if defined(__SANITIZE_ADDRESS__) || defined(FORCE_GC_AT_MALLOC)
]=] [=[
/* rccfrg: и под ASan Clang — без распределителя мелких блоков (cmake/PatchQuickJS.cmake, правка 12). */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define RCCFRG_QUICKJS_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(RCCFRG_QUICKJS_ASAN) || defined(FORCE_GC_AT_MALLOC)
]=])

    # Error.stackTraceLimit: его сеттер (js_error_set_stackTraceLimit) не освобождает прежнее значение — объект
    # в нём утёк бы, и JS_FreeRuntime в отладочной сборке падал бы на assert. Правка не нужна: движок заменяет
    # свойство постоянным значением 10 до кода плагинов (prepareGlobals), и сеттер недостижим (тест «Error.
    # stackTraceLimit — объект, потом число…» в engine/script/tests/script_tests.cpp).

    file(WRITE "${output}.new" "${text}")
    file(COPY_FILE "${output}.new" "${output}" ONLY_IF_DIFFERENT)
    file(REMOVE "${output}.new")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
endfunction()
