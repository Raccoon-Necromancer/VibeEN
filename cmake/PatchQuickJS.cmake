# Правки QuickJS-ng для лимита времени вызова плагина (engine/script/src/script_engine.cpp) и перенос
# исправлений из master QuickJS-ng, которых нет в выпуске (правки 5–21).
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

    file(WRITE "${output}.new" "${text}")
    file(COPY_FILE "${output}.new" "${output}" ONLY_IF_DIFFERENT)
    file(REMOVE "${output}.new")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
endfunction()
