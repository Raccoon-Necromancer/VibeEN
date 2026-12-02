# Правки QuickJS-ng для лимита времени вызова плагина (engine/script/src/script_engine.cpp) и перенос
# исправления из master QuickJS-ng, которого нет в выпуске (правка 5).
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

    # Error.stackTraceLimit: его сеттер (js_error_set_stackTraceLimit) не освобождает прежнее значение — объект
    # в нём утёк бы, и JS_FreeRuntime в отладочной сборке падал бы на assert. Правка не нужна: движок заменяет
    # свойство постоянным значением 10 до кода плагинов (prepareGlobals), и сеттер недостижим (тест «Error.
    # stackTraceLimit — объект, потом число…» в engine/script/tests/script_tests.cpp).

    file(WRITE "${output}.new" "${text}")
    file(COPY_FILE "${output}.new" "${output}" ONLY_IF_DIFFERENT)
    file(REMOVE "${output}.new")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
endfunction()
