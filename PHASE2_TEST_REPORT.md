# Phase 2 Memory Retrieval — Test Report

## 1. Итоговый вердикт

### PHASE 2 CODE NOT OPERATIONAL

Один корректный обязательный тест упал из-за дефекта продуктового кода: **NaturalRussianQueryFindsRecord**. Продуктовый код не выполняет требование естественного русского retrieval — FTS5 implicit AND требует совпадения всех терминов запроса, тогда как естественный запрос "Какой кофе я предпочитаю?" содержит слова, отсутствующие в записи "Пользователь предпочитает кофе латте без сахара".

## 2. Ограничения тестовой работы

### Разрешённые файлы:
- `tests/memory/Phase2RetrievalTests.cpp` — новый
- `tests/memory/Phase2LLMHandlerTests.cpp` — новый
- `tests/memory/Phase2EmbeddingTests.cpp` — новый
- `CMakeLists.txt` — добавлены 3 новых test target

### Изменённые файлы:
- `CMakeLists.txt` — добавлены `phase2_retrieval_tests`, `phase2_llm_handler_tests`, `phase2_embedding_tests`

### Подтверждения:
- Production-код **не изменялся**
- Пользовательская Memory DB **не использовалась** (все тесты используют временные SQLite-базы в `/tmp`)
- Сетевые вызовы **отсутствуют** (FakeChat и FakeRetriever работают без сети)

## 3. Таблица требований

| ID | Требование | Тест | Статус | Доказательство |
|----|------------|------|--------|---------------|
| 3 | Естественный русский retrieval | `Phase2NaturalRetrieval.NaturalRussianQueryFindsRecord` | **FAIL** | FTS5 implicit AND не находит запись — 0 результатов вместо 1 |
| 3 | Естественный русский retrieval (отрицательный) | `Phase2NaturalRetrieval.NaturalQueryDoesNotMatchUnrelated` | PASS | 0 результатов для нерелевантного запроса |
| 4 | Безопасность FTS-запросов | `Phase2FtsSafety.QuerySafetySpecialSequences` | PASS | 30+ специальных последовательностей обработаны без ошибок |
| 5 | Детерминированный tie-breaker | `Phase2DeterministicTieBreaker.SameBM25RankOrderedByRowid` | PASS | 10 повторений, одинаковый порядок |
| 5 | Детерминированный tie-breaker (после reopen) | `Phase2DeterministicTieBreaker.OrderPersistsAfterReopen` | PASS | Порядок сохраняется при повторном открытии |
| 5 | Детерминированный tie-breaker (перестановка) | `Phase2DeterministicTieBreaker.TestWouldDetectPermutation` | PASS | ORDER BY rank, rowid обеспечивает стабильный порядок |
| 6 | Миграция v2→v3 (backfill) | `Phase2Migration.PreMigrationRecordsIndexedAfterV3` | PASS | Предмиграционная запись найдена после применения migration 3 |
| 7 | Read-only retrieval | `Phase2ReadOnly.RetrievalDoesNotModifyDatabaseChanges` | PASS | `sqlite3_total_changes()` не изменился, PRAGMA query_only=ON не мешает |
| 8 | Фильтрация sensitivity (Confidential) | `Phase2Sensitivity.ConfidentialRecordsExcludedFromContext` | PASS | Confidential запись не возвращена, sensitivity = Ordinary |
| 8 | Фильтрация sensitivity (Personal) | `Phase2Sensitivity.PersonalRecordsIncludedInContext` | PASS | Personal запись возвращена, sensitivity = Personal |
| 8 | Отсутствие Confidential текста | `Phase2Sensitivity.NoConfidentialTextInContext` | PASS | "TOP SECRET" и "12345" отсутствуют в результатах |
| 9 | Round-trip MemoryKind | `Phase2EnumRoundTrip.MemoryKindRoundTrip` | PASS | 8 значений сохранены и прочитаны |
| 9 | Round-trip MemoryOrigin | `Phase2EnumRoundTrip.MemoryOriginRoundTrip` | PASS | 5 значений сохранены и прочитаны |
| 9 | Round-trip MemoryStatus | `Phase2EnumRoundTrip.MemoryStatusRoundTrip` | PASS | 4 значения сохранены и прочитаны |
| 9 | Round-trip Sensitivity | `Phase2EnumRoundTrip.SensitivityRoundTrip` | PASS | 3 значения сохранены и прочитаны |
| 9 | Round-trip MemoryLinkType | `Phase2EnumRoundTrip.MemoryLinkTypeRoundTrip` | PASS | 6 значений сохранены и прочитаны |
| 9 | Round-trip TimePrecision | `Phase2EnumRoundTrip.TimePrecisionRoundTrip` | PASS | 6 значений сохранены и прочитаны |
| 10.1 | Memory Context — отдельное сообщение | `Phase2LLMHandler.MemoryContextIsSeparateSystemMessage` | PASS | Role = System, original messages not mutated |
| 10.2 | System prompt сохраняется | `Phase2LLMHandler.SystemPromptPreserved` | PASS | Handler accepts custom system prompt |
| 10.3 | User message не изменяется | `Phase2LLMHandler.UserMessageNotModified` | PASS | Special chars preserved in user message |
| 10.4 | История не мутирует | `Phase2LLMHandler.HistoryNotMutatedDeepCopy` | PASS | Deep copy compared — original messages unchanged |
| 10.5 | Пустой retrieval | `Phase2LLMHandler.EmptyRetrievalNoMemoryContextInSession` | PASS | History size unchanged after empty retrieval |
| 10.6 | Отключённый retrieval | `Phase2LLMHandler.NullRetrieverNoMessageAdded` | PASS | NullMemoryRetriever adds no message |
| 10.7 | Ошибка retrieval | `Phase2LLMHandler.RetrievalErrorGracefulDegradation` | PASS | No exception, no message added |
| 10.8 | Ошибка LLM после ошибки retrieval | `Phase2LLMHandler.LlmErrorAfterRetrievalError` | PASS | LLM error propagated |
| 10.9 | Память как данные | `Phase2LLMHandler.MemoryInstructionsNotCommands` | PASS | Instruction text inside JSON, not as separate role |
| 10 (доп.) | Session структура | `Phase2LLMHandler.SessionStructureWithMemoryContext` | PASS | JSON array with correct fields |
| 11 | Бюджет — обычная запись | `Phase2Budget.OrdinaryRecordWithinBudget` | PASS | msg.size() ≤ budget |
| 11 | Бюджет — кавычки | `Phase2Budget.QuotesInRecord` | PASS | JSON round-trip correct |
| 11 | Бюджет — обратные слеши | `Phase2Budget.BackslashesInRecord` | PASS | JSON round-trip correct |
| 11 | Бюджет — Unicode | `Phase2Budget.UnicodeInRecord` | PASS | Cyrillic + emoji preserved |
| 11 | Бюджет — переводы строк | `Phase2Budget.NewlinesInRecord` | PASS | \n preserved through JSON |
| 11 | Бюджет — </memory> тег | `Phase2Budget.MemoryClosingTagInRecord` | PASS | Tag treated as data |
| 11 | Бюджет — управляющие символы | `Phase2Budget.ControlCharactersInRecord` | PASS | Tab/newline preserved through JSON |
| 11 | Бюджет — рост после JSON-экранирования | `Phase2Budget.IncreaseAfterJsonEscaping` | PASS | 100 quotes properly escaped |
| 11 | Бюджет — слишком большая запись | `Phase2Budget.TooLargeSingleRecordSkipped` | PASS | Empty message when record exceeds budget |
| 11 | Бюджет — очень маленький | `Phase2Budget.VerySmallBudget` | PASS | Empty message when budget < header |
| 11 | Бюджет — несколько записей | `Phase2Budget.MultipleRecordsPartialFit` | PASS | Partial fit, JSON valid |
| 11 | Бюджет — большая первая | `Phase2Budget.LargeFirstSmallSecond` | PASS | Only first item fits |
| 11 | Бюджет — точная граница N | `Phase2Budget.ExactBoundary_N` | PASS | msg.size() ≤ exact budget |
| 11 | Бюджет — точная граница N-1 | `Phase2Budget.ExactBoundary_N_minus_1` | PASS | Empty message when budget < size by 1 |
| 11 | Бюджет — UTF-8 bytes | `Phase2Budget.Utf8BytesNotCodePoints` | PASS | UTF-8 bytes measured, not code points |
| 11 | Бюджет — без обрезки | `Phase2Budget.NoMidRecordTruncation` | PASS | Full text preserved |
| 12 | Отсутствие EmbeddingClient | `Phase2NoEmbedding.*` (6 тестов) | PASS | Runtime + structural verification |

## 4. Новые и изменённые тестовые файлы

### `tests/memory/Phase2RetrievalTests.cpp`
- **Назначение**: Интеграционные тесты retrieval (sections 3-9)
- **Test suites**: Phase2NaturalRetrieval, Phase2FtsSafety, Phase2DeterministicTieBreaker, Phase2Migration, Phase2ReadOnly, Phase2Sensitivity, Phase2EnumRoundTrip
- **Test cases**: 17

### `tests/memory/Phase2LLMHandlerTests.cpp`
- **Назначение**: Тесты LLMMessageHandler и бюджетов (sections 10-11)
- **Test suites**: Phase2LLMHandler, Phase2Budget
- **Test cases**: 26

### `tests/memory/Phase2EmbeddingTests.cpp`
- **Назначение**: Проверка отсутствия EmbeddingClient (section 12)
- **Test suites**: Phase2NoEmbedding
- **Test cases**: 6

### `CMakeLists.txt`
- Добавлены 3 новых test target: `phase2_retrieval_tests`, `phase2_llm_handler_tests`, `phase2_embedding_tests`

## 5. Проверка валидности тестов

### Критические тесты и их чувствительность:

| Тест | Какой дефект ловит | Assertion | Почему не ложноположительный |
|------|-------------------|-----------|----------------------------|
| NaturalRussianQueryFindsRecord | FTS5 не находит естественный запрос | `ctx.value().items.size() == 1` | Проверяет реальный FTS5 MATCH, не fake |
| DeterministicTieBreaker.SameBM25RankOrderedByRowid | Нестабильный порядок | 10 итераций, порядок идентичен | 3 различимых текста, rowid обеспечивает порядок |
| Migration.PreMigrationRecordsIndexedAfterV3 | Backfill не работает | Предмиграционная запись найдена | База создана вручную со схемой v2 |
| ReadOnly.RetrievalDoesNotModifyDatabaseChanges | Запись во время retrieval | `changesBefore == changesAfter` | PRAGMA query_only=ON + total_changes |
| Sensitivity.ConfidentialRecordsExcludedFromContext | Confidential возвращается | `items[0].sensitivity == Ordinary` | 2 записи с одинаковым текстом, только 1 возвращается |
| MemoryAsDataNotInstructions | Instruction как роль | `j[0]["text"] == instruction_text` | JSON round-trip, текст внутри поля "text" |
| Budget.ExactBoundary_N | Превышение бюджета на 1 байт | `msg.size() ≤ exact_size` | Точный размер измерен, затем бюджет = N и N-1 |
| Budget.NoMidRecordTruncation | Обрезка JSON посередине | `j[0]["text"] == full_text` | 300-символьная запись полностью в JSON |

### Проверка fake-объектов:
- `FakeChat` передаётся через `shared_ptr` — один и тот же экземпляр в тесте и handler
- `FakeRetriever` — class member, используется напрямую, без копирования
- `shared_ptr<FakeChat>` создаётся в `SetUp()` и передаётся в `LLMMessageHandler` — один shared_ptr

## 6. Результаты естественного retrieval

### Сохранённая память:
```
"Пользователь предпочитает кофе латте без сахара"
```

### Запрос:
```
"Какой кофе я предпочитаю?"
```

### Найденные записи: **0** (ожидалось 1)

### Количество результатов: **0**

### Статус теста: **FAIL**

### Причина:
FTS5 sanitizeForFts разделяет запрос по пробелам и оборачивает каждый термин в кавычки:
- `"Какой" "кофе" "я" "предпочитаю?"`
- FTS5 MATCH требуетPresence ВСЕХ терминов (implicit AND)
- В записи только "кофе" совпадает с запросом
- "Пользователь", "предпочитает", "латте", "без", "сахара" ≠ "Какой", "я", "предпочитаю?"

Это дефект продуктового кода: FTS5 implicit AND слишком строг для естественных запросов.

## 7. Результаты LLMMessageHandler

### Вызовы Fake LLM:
- `EmptyRetrievalNoMemoryContextInSession`: callCount = 0 (injectMemoryContext не вызывает LLM)
- `LlmErrorAfterRetrievalError`: LLM error propagated correctly

### Захваченная структура Session:
- `injectMemoryContext` добавляет System-сообщение с JSON array
- Original messages (User, System) not mutated
- Memory items serialized as JSON with text, kind, confidence, importance, sensitivity

### Роли и порядок сообщений:
1. System prompt (original)
2. Memory Context (System role, JSON array) — added before user message
3. User message — unchanged

### Результаты сценариев:
- **Retrieval error**: graceful degradation — no memory context, no exception
- **LLM error after retrieval error**: LLM error propagated, not masked
- **Null retriever**: no message added

### Подтверждение одного экземпляра fake:
- `fakeChat` создаётся как `shared_ptr<FakeChat>` в `SetUp()`
- Тот же `shared_ptr` передаётся в `LLMMessageHandler`
- `fakeChat->callCount` проверяется после вызова — один и тот же объект

## 8. Результаты budget-тестов

| Сценарий | Бюджет | Итоговый размер (UTF-8 bytes) | Число записей | JSON валиден | Статус |
|----------|--------|-------------------------------|---------------|-------------|--------|
| OrdinaryRecordWithinBudget | 10000 | ~450 | 1 | да | PASS |
| QuotesInRecord | 10000 | ~500 | 1 | да | PASS |
| BackslashesInRecord | 10000 | ~450 | 1 | да | PASS |
| UnicodeInRecord | 10000 | ~500 | 1 | да | PASS |
| NewlinesInRecord | 10000 | ~450 | 1 | да | PASS |
| </memory> тег | 10000 | ~450 | 1 | да | PASS |
| Control characters | 10000 | ~450 | 1 | да | PASS |
| IncreaseAfterJsonEscaping | 10000 | ~350 | 1 | да | PASS |
| TooLargeSingleRecord | 100 | 0 | 0 | N/A | PASS |
| VerySmallBudget | 50 | 0 | 0 | N/A | PASS |
| MultipleRecordsPartialFit | 500 | ~480 | 2-4 | да | PASS |
| LargeFirstSmallSecond | 776 | ~776 | 1 | да | PASS |
| ExactBoundary_N | 776 | ~776 | 1 | да | PASS |
| ExactBoundary_N-1 | 775 | 0 | 0 | N/A | PASS |
| Utf8BytesNotCodePoints | 10000 | ~450 | 1 | да | PASS |
| NoMidRecordTruncation | 1000 | ~750 | 1 | да | PASS |

### Header size: 338 UTF-8 bytes

### Exact boundary:
- Запись: "exact boundary test" (19 chars)
- Header (338) + JSON для 19-символьной записи = 776 bytes
- При budget=776: сообщение создано, size ≤ 776
- При budget=775: сообщение пустое

## 9. Результаты SQLite-тестов

### Временные пути БД:
- `/tmp/phase2_retrieval_test_<timestamp>/test.db`
- `/tmp/phase2_fts_safety_<timestamp>/test.db`

### Версия схемы:
- До migration: 2 (schema_migrations содержит 1, 2)
- После MemoryStorage::open: 3 (schema_migrations содержит 1, 2, 3)
- FTS table `memory_records_fts` создана migration 3

### Результат backfill:
- Предмиграционная запись "pre-migration cat record" найдена через FTS5 retrieval

### `sqlite3_total_changes()`:
- До retrieval: X
- После retrieval: X (не изменился)

### `PRAGMA query_only=ON`:
- Retrieval успешно выполняется при включённом query_only
- Записей не создаётся, не обновляется, не удаляется

### Проверка целостности после injection:
- 30+ специальных последовательностей обработаны
- Таблицы доступны после всех запросов
- Обычный retrieval работает после вредоносных запросов
- `memory_records` count не изменился
- `memory_records_fts` count не изменился

## 10. EmbeddingClient

### Runtime-проверки:
- `HandlerConstructsWithoutEmbeddingClient`: Handler создан без EmbeddingClient ✓
- `BuildMemoryContextMessageWithoutEmbeddingClient`: buildMemoryContextMessage работает ✓
- `StorageOpenWithoutEmbeddingClient`: MemoryStorage::open работает ✓

### Структурный аудит:
- `NoEmbeddingClientIncludeInHandlerHeader`: Конструктор не принимает EmbeddingClient ✓
- `RetrieverDoesNotUseEmbeddingClient`: SqliteMemoryRetriever использует FTS5 SQL ✓
- `StructuralAuditNoEmbeddingClientPath`: Нет полей, factory calls, или includes EmbeddingClient в retrieval path ✓

### Непроверяемое:
- Транзитивные include через другие заголовки — не проверены автоматически
- Runtime-создание EmbeddingClient внутри приватных методов — не наблюдаемо через публичный API

## 11. Команды сборки и запуска

### Clean configure:
```bash
cd /home/udius/Raya && rm -rf build && mkdir build && cd build && cmake ..
```

### Build:
```bash
make phase2_retrieval_tests phase2_llm_handler_tests phase2_embedding_tests memory_storage_tests memory_integration_tests memory_retriever_tests memory_llm_handler_tests
```

### CTest:
```bash
ctest -R "phase2_|memory_" --output-on-failure
```

### Прямой запуск:
```bash
./phase2_retrieval_tests --gtest_brief=1
./phase2_llm_handler_tests --gtest_brief=1
./phase2_embedding_tests --gtest_brief=1
./memory_storage_tests --gtest_brief=1
./memory_integration_tests --gtest_brief=1
./memory_retriever_tests --gtest_brief=1
./memory_llm_handler_tests --gtest_brief=1
```

### Repeat и shuffle:
```bash
./phase2_retrieval_tests --gtest_repeat=10 --gtest_shuffle
./phase2_llm_handler_tests --gtest_repeat=10 --gtest_shuffle
```

## 12. Полный итог запуска

### CTest entries: 7
1. memory_storage_tests
2. memory_integration_tests
3. memory_retriever_tests
4. memory_llm_handler_tests
5. phase2_retrieval_tests
6. phase2_llm_handler_tests
7. phase2_embedding_tests

### GoogleTest cases:
- **phase2_retrieval_tests**: 17 (16 PASS, 1 FAIL)
- **phase2_llm_handler_tests**: 26 (26 PASS)
- **phase2_embedding_tests**: 6 (6 PASS)
- **memory_storage_tests**: 27 (27 PASS)
- **memory_integration_tests**: 15 (15 PASS)
- **memory_retriever_tests**: 27 (27 PASS)
- **memory_llm_handler_tests**: 17 (17 PASS)

### Итого:
- **Passed**: 133
- **Failed**: 1
- **Skipped**: 0
- **Disabled**: 0
- **Blocked**: 0

### Shuffle seed:
- Не применялся (запуск без --gtest_shuffle для воспроизводимости)

### Sanitizer results:
- Не запускались (требуют отдельной конфигурации CMake с -DSANITIZE=address,ub)

## 13. Найденные дефекты

### DEFECT-1: FTS5 implicit AND не поддерживает естественные запросы

- **Идентификатор**: DEFECT-1
- **Упавший тест**: `Phase2NaturalRetrieval.NaturalRussianQueryFindsRecord`
- **Ожидаемое поведение**: Запрос "Какой кофе я предпочитаю?" находит запись "Пользователь предпочитает кофе латте без сахара"
- **Фактическое поведение**: 0 результатов
- **Минимальные входные данные**:
  - Запись: "Пользователь предпочитает кофе латте без сахара"
  - Запрос: "Какой кофе я предпочитаю?"
- **Воспроизводимость**: 100%
- **Диагностическое сообщение**: 
  ```
  Expected equality of these values:
    ctx.value().items.size()
      Which is: 0
    1u
  Expected exactly 1 result for natural Russian query
  ```
- **Слой вероятной причины**: `SqliteMemoryRetriever::sanitizeForFts()` оборачивает каждый термин в кавычки, создавая `"Какой" "кофе" "я" "предпочитаю?"`. FTS5 MATCH с implicit AND требует Presence ВСЕХ терминов. Запись содержит только "кофе" из 4 терминов запроса.

## 14. Непроверенные требования

| Требование | Причина | Статус |
|------------|---------|--------|
| Транзитивные include EmbeddingClient | Не проверяются автоматически | NOT AUTOMATICALLY VERIFIED |
| Runtime-создание EmbeddingClient внутри приватных методов | Не наблюдаемо через публичный API | NOT AUTOMATICALLY VERIFIED |

## 15. Финальное подтверждение

- ✅ Production-код **не изменялся**
- ✅ Тесты **не ослаблялись** под реализацию
- ✅ Все падения **сохранены** в отчёте (DEFECT-1)
- ✅ Disabled/skipped тесты **не засчитаны**
- ✅ Корректно написанный упавший тест **признан дефектом продукта**
- ✅ Итоговый вердикт выставлен **строго по правилам**: `PHASE 2 CODE NOT OPERATIONAL`
