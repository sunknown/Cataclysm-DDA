# Отчёт watchdog «baton held for 30 s»: диагностика и фикс — план реализации

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development
> (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use
> checkbox (`- [ ]`) syntax for tracking.

**Goal:** доказать, почему watchdog написал `participant world has held the baton for 30017 ms`,
и устранить причину кодом: либо убрать реальное удержание батона миром, либо исправить
измерение/подавление в самом watchdog; в обоих случаях с регрессионным тестом.

**Architecture:** сначала трассировка: каждый переход батона и фазы мира пишутся в
`config/debug.log` (D_INFO) и в тест-видимый ring-buffer планировщика. Затем ручное
воспроизведение по сценарию из §1 и вердикт по трассе. Только после вердикта — фикс одной из
двух веток (артефакт измерения либо реальная задержка) и тест, доказывающий его отсутствие.
До трассы планировщик не меняется, порог 30000 мс не трогается.

**Tech Stack:** C++17, `std::thread`/`std::mutex`/`std::condition_variable`, Catch2 v2.13.10,
`mp_sched`, `tests/mp_sched_test.cpp`, серверная сборка `MP_SERVER=1`.

**Spec:** отдельного дизайн-документа нет; требования — §1 и Global Constraints этого плана
(наблюдение из ручного прогона 2026-11-19, лог `.data/mp-srv/config/debug.log`).

## Global Constraints

- **Ветка:** `fix/mp-watchdog` от `mp`. В `mp` вливать только после ручного прогона
  пользователя; до вердикта ветка локальная.
- **Артефакты:** всё временное — в `.data/` (профили, логи, трассы), не в `/tmp`.
- **Сборка сервера:** `make -j$(nproc) CCACHE=1 TESTS=1 MULTIPLAYER=1 MP_SERVER=1 BUILD_PREFIX=mpserver-`.
  **Клиента:** `make -j$(nproc) CCACHE=1 TILES=0 MULTIPLAYER=1`. `RELEASE=0` — ассерты живые.
- **Тесты:** `tests/mpserver-cata_test "[mp]" --rng-seed 1 --user-dir=.data/<run>/`;
  полный прогон — `python3 tools/run_tests_parallel.py -j $(nproc) --seed 1` с диффом к
  известным падениям, а не «абсолютно зелёный».
- **Watchdog остаётся громким:** реальный ст stall обязан отчитываться ровно один раз;
  объявленное ожидание мира (`world_waiting`) — подавляться. Ослабление порога или
  отключение отчёта без доказательства запрещено.
- **Стиль:** 100 колонок, комментарии по-английски; `astyle` на машине недоступен (3.4.13 не
  принимает флаги репозитория) — проверка руками.
- **Коммиты:** `feat(mp):`/`fix(mp):`/`docs(mp):`, без `Co-Authored-By`.

## 1. Наблюдаемое и гипотезы

Лог ручного прогона 2026-11-19 (`.data/mp-srv/config/debug.log`):

```
13:09:51 INFO : mp server: "Cory Augustine" disconnected after 4m37s; the session continues
13:10:16 WARNING : mp sched: participant world has held the baton for 30017 ms
```

Код: `mp_sched_start_watchdog()` (`src/mp/mp_sched.cpp:338-381`), порог `MP_WATCHDOG_MS = 30000`
(`src/mp/mp_server_main.h:19`), запуск в `src/mp/mp_server_main.cpp:1265`. Watchdog опрашивает
`holder()` раз в 100 мс и сбрасывает таймер только если **в момент опроса** увидел другого
держателя; подавляет отчёт, если `world_waiting()` истинно (`mp_sched.cpp:361-368`).
`world_waiting_` выставляется в `do_turn.cpp:877` **после** возврата из `wait_for_request`, а
снимается в `do_turn.cpp:863,886`.

Две гипотезы, обе проверяемые трассой:

- **A. Артефакт измерения.** Между опросами батон много раз переходил world↔слот (например,
  world уступает парковочному слоту, тот сразу возвращает батон), а опрос каждый раз заставал
  `world`; таймер не сбрасывался. Плюс `world_waiting_` в момент долгого ожидания ещё false,
  потому что выставляется после возврата.
- **B. Реальное удержание.** Мир (или поток слота, ошибочно считающийся миром) действительно
  выполнял код > 30 с, не отдавая батон; фазы мира в трассе покажут, какой участок.

## Review Focus

1. **Частые смены держателя между опросами** не должны накапливаться в ложный «stall»
   (тест Task 3A `rapid_handoffs_do_not_report_a_stall`).
2. **Объявленное ожидание мира** подавляет отчёт с момента входа в ожидание до выхода, а не
   только после возврата (Task 3A: перенос `set_world_waiting` + существующий тест
   `a_declared_wait_suppresses_the_watchdogs_report`).
3. **Реальный ст stall** по-прежнему даёт ровно один отчёт с именем виновника (существующий
   тест `the_watchdog_reports_a_stall_once_not_repeatedly` обязан остаться зелёным).
4. **Остановка сессии** при работающем watchdog не даёт ни зависания, ни ложного отчёта
   (тест Task 3A `the_watchdog_leaves_quietly_when_the_session_stops`).
5. **Трасса снимается из теста без гонок**: `trace_snapshot()` стабилен и не зависит от
   `DebugLog` (тест Task 1).

---

### Task 1: Трасса переходов батона и фаз мира

**Files:**
- Modify: `src/mp/mp_sched.h`, `src/mp/mp_sched.cpp`
- Modify: `src/do_turn.cpp`
- Test: `tests/mp_sched_test.cpp`

**Interfaces:**
- Consumes: `mp_sched::release_to()`, `mp_sched::yield_to()`, `mp_sched::wait_for_turn()`,
  `mp_sched::holder()`.
- Produces:
  - `size_t mp_sched::holder_generation() const;` — монотонный счётчик смен держателя,
    увеличивается под тем же мьютексом в `release_to()` и `yield_to()`.
  - `std::vector<std::string> mp_sched::trace_snapshot() const;` — до 256 последних записей
    вида `"<gen> <holder> <reason>"`, где `holder` — `world` или номер слота.
  - `void mp_sched_trace_phase( const char *phase );` — свободная функция; без активного
    планировщика — no-op, иначе добавляет запись `<gen> <holder> <phase>`.
  - Каждая запись трассы дополнительно уходит в `DebugLog( D_INFO, D_MAIN )`, чтобы попадать
    в `config/debug.log` ручного прогона.

- [ ] **Step 1: Написать падающий тест**

```cpp
TEST_CASE( "a_baton_handoff_is_traced_with_its_generation", "[mp]" )
{
    mp_sched sched( 2 );
    mp_set_active_sched( &sched );
    const size_t gen0 = sched.holder_generation();

    sched.release_to( mp_sched::world, 1 );
    CHECK( sched.holder_generation() == gen0 + 1 );
    mp_sched_trace_phase( "turn-start" );

    const std::vector<std::string> trace = sched.trace_snapshot();
    REQUIRE( trace.size() >= 2 );
    CHECK( trace.back().find( "turn-start" ) != std::string::npos );

    sched.release_to( 1, mp_sched::world );
    CHECK( sched.holder_generation() == gen0 + 2 );
    mp_set_active_sched( nullptr );
}
```

- [ ] **Step 2: Прогнать — не собирается**

Run: `make -j$(nproc) CCACHE=1 TESTS=1 MULTIPLAYER=1 MP_SERVER=1 BUILD_PREFIX=mpserver- && tests/mpserver-cata_test "a_baton_handoff_is_traced_with_its_generation" --rng-seed 1 --user-dir=.data/mp-wd-t1/`
Expected: ошибка компиляции на `holder_generation`, `trace_snapshot`, `mp_sched_trace_phase`.

- [ ] **Step 3: Реализовать**

`mp_sched.h/.cpp`: `holder_generation_` (под мьютексом), `std::deque<std::string> trace_`
(кольцо на 256), запись в `release_to`/`yield_to`/`mp_sched_trace_phase`; `DebugLog(D_INFO,
D_MAIN)` рядом. `do_turn.cpp`: маркеры `turn-start`, `poll-begin`, `poll-end`, `tail-begin`,
`tail-end`, `park` через `mp_sched_trace_phase`. Существующую семантику планировщика не менять.

- [ ] **Step 4: Прогнать — зелено**

Run: `tests/mpserver-cata_test "[mp]" --rng-seed 1 --user-dir=.data/mp-wd-t1/`
Expected: PASS, включая существующие тесты watchdog.

- [ ] **Step 5: Коммит**

```bash
git add src/mp/mp_sched.h src/mp/mp_sched.cpp src/do_turn.cpp tests/mp_sched_test.cpp
git commit -m "feat(mp): trace every baton handoff and world phase"
```

---

### Task 2: Воспроизведение и вердикт

**Files:**
- Create: `docs/superpowers/reports/2026-11-19-baton-hold-diagnosis.md`

**Interfaces:**
- Consumes: трассу Task 1.
- Produces: отчёт с вердиктом `A` (артефакт измерения) или `B` (реальное удержание) и, для `B`,
  именем участка `do_turn`, который держал батон.

- [ ] **Step 1: Собрать обе стороны**

Run: `make -j$(nproc) CCACHE=1 TESTS=1 MULTIPLAYER=1 MP_SERVER=1 BUILD_PREFIX=mpserver-` и
`make -j$(nproc) CCACHE=1 TILES=0 MULTIPLAYER=1`
Expected: оба бинарника собраны; `tests/mpserver-cata_test` существует.

- [ ] **Step 2: Свежие профили и запуск**

Run:
```bash
rm -rf .data/mp-wd-srv .data/mp-wd-bo .data/mp-wd-ada
mkdir -p .data/mp-wd-srv
./mpserver-cataclysm-server --server 4400 --world coop-wd --players 2 \
  --userdir .data/mp-wd-srv 2>&1 | tee .data/mp-wd-srv.log
```
Клиенты (два терминала, одинаковый размер): `./cataclysm --connect 127.0.0.1:4400
--username Bo --userdir .data/mp-wd-bo` и то же для `Ada` с `.data/mp-wd-ada`.

Expected: `game started in world "coop-wd"`.

- [ ] **Step 3: Сценарий, который дал отчёт**

1. Оба выбирают персонажа (`r`, Enter), играют ~1 минуту.
2. Мышь у Bo остаётся над картой (подсказка открыта).
3. Bo закрывается (Ctrl-C в его терминале) — сессия продолжается.
4. Ada продолжает действовать клавишами 40–60 с.
5. Собрать: `grep -n "mp sched" .data/mp-wd-srv/config/debug.log` и окрестности строки
   `held the baton` в трассе.

Expected: либо строка watchdog отсутствует (сценарий не воспроизвёлся — повторить 3 раза,
зафиксировать в отчёте), либо присутствует вместе с трассой смен держателя.

- [ ] **Step 4: Вердикт в отчёте**

Записать в `docs/superpowers/reports/2026-11-19-baton-hold-diagnosis.md`: выдержку трассы,
число смен держателя между опросами, значение `world_waiting`, и вердикт `A` или `B` с
доказательством. Если воспроизвести не удалось — зафиксировать это как отдельный исход и
перейти к Task 3A (измерение всё равно доказано неверным по коду: флаг ставится после
возврата из ожидания).

- [ ] **Step 5: Коммит**

```bash
git add docs/superpowers/reports/2026-11-19-baton-hold-diagnosis.md
git commit -m "docs(mp): baton-hold trace and diagnosis"
```

---

### Task 3: Фикс по вердикту

**Files (ветка A):** `src/mp/mp_sched.h`, `src/mp/mp_sched.cpp`, `src/do_turn.cpp`,
`tests/mp_sched_test.cpp`.
**Files (ветка B):** те, что назовёт отчёт Task 2, плюс регрессионный тест в
`tests/mp_sched_test.cpp` или `tests/mp_session_test.cpp`.

**Interfaces:**
- Consumes: `holder_generation()`, `trace_snapshot()` из Task 1.
- Produces (ветка A): watchdog сбрасывает таймер при любом **наблюдённом** изменении
  `holder_generation()`, а `world_waiting` истинно всё время `wait_for_request`.
- Produces (ветка B): устранённый участок удержания.

- [ ] **Step 1: Выбрать ветку по отчёту Task 2**

`A` — трасса показывает много смен между опросами, либо воспроизвести не удалось;
`B` — трасса показывает один неизменный holder на интервале > 30 с и фазу мира, в которой
это произошло. Записать выбор в отчёт.

- [ ] **Step 2: Написать падающий тест (ветка A)**

```cpp
TEST_CASE( "rapid_handoffs_do_not_report_a_stall", "[mp]" )
{
    mp_sched sched( 2 );
    mp_sched_start_watchdog( sched, /*threshold_ms=*/10 );

    // Пинг-понг быстрее 100-мс опроса: мир отдаёт батон слоту, слот сразу
    // возвращает. Старый watchdog видит на каждом опросе holder == world и
    // копит время, хотя батон двигался.
    std::thread player( [&]() {
        while( true ) {
            sched.wait_for_turn( 1 );
            if( mp_sched_stopping() ) {
                return;
            }
            sched.release_to( 1, mp_sched::world );
        }
    } );

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds( 300 );
    while( std::chrono::steady_clock::now() < deadline ) {
        sched.release_to( mp_sched::world, 1 );
        sched.wait_for_turn( mp_sched::world );
    }
    // Дальше слот паркуется штатно: не даём watchdog отчитаться за простой
    // после цикла, который к предмету теста не относится.
    sched.set_world_waiting( true );
    sched.shut_down();
    player.join();
    CHECK( sched.watchdog_report_count() == 0 );
}

TEST_CASE( "the_watchdog_leaves_quietly_when_the_session_stops", "[mp]" )
{
    mp_sched sched( 1 );
    mp_sched_start_watchdog( sched, /*threshold_ms=*/1000 );
    std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
    sched.shut_down();  // join() внутри: зависание здесь = провал теста
    CHECK( sched.watchdog_report_count() == 0 );
}
```

Для ветки B тест — минимальный детерминированный репро участка, названного отчётом; без
фикса он должен падать по `watchdog_report_count()`/assert, с фиксом — проходить.

- [ ] **Step 3: Прогнать — падает**

Run: `tests/mpserver-cata_test "rapid_handoffs_do_not_report_a_stall,the_watchdog_leaves_quietly_when_the_session_stops" --rng-seed 1 --user-dir=.data/mp-wd-t3/`
Expected (A): `rapid_handoffs_do_not_report_a_stall` — FAIL: отчёт есть, потому что `holder()` в
момент опроса всегда `world`, хотя поколение менялось. `the_watchdog_leaves_quietly...` —
PASS уже сейчас: это страж от зависания/ложного отчёта при остановке, а не RED-тест.
Expected (B): FAIL по репро участка, названного отчётом.

- [ ] **Step 4: Реализовать (ветка A)**

`holder_generation_` увеличивается в `release_to`/`yield_to` (Task 1). Watchdog хранит
`last_gen`; сбрасывает `since`, если `gen != last_gen` **или** `holder != last`. В
`do_turn.cpp` вызов `set_world_waiting( true )` переносится **до** `wait_for_request`, а
`false` — сразу после возврата; порядок с `yield_to` не меняется.

- [ ] **Step 5: Прогнать — зелено**

Run: `tests/mpserver-cata_test "[mp]" --rng-seed 1 --user-dir=.data/mp-wd-t3/`
Expected: PASS; `the_watchdog_reports_a_stall_once_not_repeatedly` и
`a_declared_wait_suppresses_the_watchdogs_report` остаются зелёными.

- [ ] **Step 6: Коммит**

```bash
git add src/mp/mp_sched.h src/mp/mp_sched.cpp src/do_turn.cpp tests/mp_sched_test.cpp
git commit -m "fix(mp): watchdog follows handoffs instead of sampling the holder"
```

---

### Task 4: Ворота, ручной повтор и передача

**Files:**
- Modify: `docs/superpowers/reports/2026-11-19-baton-hold-diagnosis.md` (результат повторного
  прогона)

- [ ] **Step 1: Автоматические ворота**

```bash
tests/mpserver-cata_test "[mp]" --rng-seed 1 --user-dir=.data/mp-wd-gate-s/
tests/cata_test "[mp],[coop]" --rng-seed 1 --user-dir=.data/mp-wd-gate/
python3 tools/run_tests_parallel.py -j $(nproc) --seed 1 --outdir .data/mp-wd-par
```
Expected: оба `[mp]`-набора зелёные; полный прогон — без новых падений относительно известных
наборов; `--outdir` внутри `.data/`.

- [ ] **Step 2: Ручной повтор**

Повторить сценарий Task 2 (мышь над картой у Bo → обрыв → 60 с игры у Ada). Expected: строки
`held the baton` либо нет, либо интервал соответствует реальной фазе мира из трассы; ложного
отчёта на частых передачах нет.

- [ ] **Step 3: Записать результат и закоммитить**

```bash
git add docs/superpowers/reports/2026-11-19-baton-hold-diagnosis.md
git commit -m "docs(mp): pin the baton-hold fix with a manual rerun"
```

- [ ] **Step 4: Передать ветку**

Сообщить пользователю команды для его ручного прогона и **не** вливать в `mp` до его вердикта.

---

## Заметки для реализующего

1. **Не менять `MP_WATCHDOG_MS`** и не отключать отчёт: цель — отличать реальный stall от
   артефакта, а не прятать сигнал.
2. **Трасса — не отладочный мусор:** ring-buffer доступен тестам, поэтому тест на частые
   передачи не зависит от парсинга `debug.log`.
3. **`world_waiting` — про ожидание, а не про факт возврата:** флаг должен быть истинным,
   пока мир стоит в `wait_for_request`.
4. **Артефакты только в `.data/`** — профили, логи, трассы; в `/tmp` ничего.
5. **Ветка B не обязана существовать:** если отчёт дал `A`, фикс — предсказуемость watchdog,
   и это законный итоговый фикс задачи.
