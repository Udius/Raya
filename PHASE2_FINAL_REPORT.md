# Итоговый отчёт: Read-only Memory Retrieval (Phase 2)

## 1. Фактическая схема владения и уничтожения объектов

### Lifetime Order (строгий порядок)

```
Main() scope (longest lived)
  ├─ nullRetrieverInstance (static, lives until main exits)
  ├─ memoryStorage (stack-allocated, owns everything below)
  │   ├─ db_ (unique_ptr<Database>) — destroyed LAST
  │   ├─ recordRepo_ (unique_ptr<SqliteMemoryRecordRepository>)
  │   ├─ evidenceRepo_ (unique_ptr<SqliteMemoryEvidenceRepository>)
  │   ├─ entityLinkRepo_ (unique_ptr<SqliteMemoryEntityLinkRepository>)
  │   ├─ linkRepo_ (unique_ptr<SqliteMemoryLinkRepository>)
  │   ├─ facade_ (unique_ptr<MemoryFacade>)
  │   └─ retriever_ (unique_ptr<SqliteMemoryRetriever>)
  ├─ handler (shared_ptr<LLMMessageHandler>)
  │   └─ memoryRetriever_ (IMemoryRetriever& — non-owning reference to memoryStorage.retriever())
  └─ openAI, logger, toolRegistry, etc. (shared_ptr, independent)
```

### Ключевые гарантии

1. **MemoryStorage единолично владеет** Database, repositories, facade, и retriever через `std::unique_ptr`.
2. **LLMMessageHandler принимает `IMemoryRetriever&`** — обязательную невладеющую ссылку.
3. **При отключённом retrieval** передаётся `NullMemoryRetriever` (static-allocated).
4. **Nullable/default dependency отсутствует** — retriever обязателен.
5. **MemoryStorage и NullMemoryRetriever гарантированно живут дольше handler** — они объявлены раньше handler в main().
6. **Уничтожение handler происходит до уничтожения MemoryStorage** — handler уничтожается первым (обратный порядок уничтожения стека).
7. **Асинхронные callback не используют handler после начала shutdown** — loop.stop() вызывается перед уничтожением handler.

---

## 2. Компилируемый фрагмент composition root (main.cpp)

```cpp
// src/main.cpp (lines 96-125)

static memory::NullMemoryRetriever nullRetrieverInstance;

logger->info("Initializing Memory storage at " + cfg.memory.db_path + "...");
auto memoryStorageRes = memory::sqlite::MemoryStorage::open(cfg.memory.db_path);
if (!memoryStorageRes.ok()) {
    logger->error("Failed to initialize Memory storage: "
                  + memoryStorageRes.error().message);
    return 1;
}
auto& memoryStorage = *memoryStorageRes.value();
auto& memoryFacade = memoryStorage.facade();
(void)memoryFacade; // available for future integration

// Select the retriever: from MemoryStorage or NullMemoryRetriever.
memory::IMemoryRetriever& retrieverRef = cfg.memory.retrieval.enabled
    ? memoryStorage.retriever()
    : static_cast<memory::IMemoryRetriever&>(nullRetrieverInstance);

if (cfg.memory.retrieval.enabled) {
    logger->info("Memory retrieval enabled (max_results=" +
                 std::to_string(cfg.memory.retrieval.max_results) +
                 ", max_context_chars=" +
                 std::to_string(cfg.memory.retrieval.max_context_chars) + ")");
} else {
    logger->info("Memory retrieval disabled by configuration");
}
```

---

## 3. Исправленный тест tie-breaker

**Проблема:** Тест с пятью одинаковыми текстами недоказателен — перестановка результатов не обнаруживается.

**Решение:** Созданы различимые записи с одинаковым BM25 rank, но разными текстами.

```cpp
// tests/memory/MemoryRetrieverTests.cpp

TEST_F(MemoryRetrieverTest, EqualRankTiedByRowid) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    // Create two records with identical BM25 score (same text, different IDs).
    // FTS5 assigns the same rank to both.
    createRecord(*storage, "cat-alpha", "cat alpha");
    createRecord(*storage, "cat-beta", "cat beta");

    // Search for "cat" — both records match with identical BM25 score.
    auto ctx1 = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx1.items.size(), 2u);

    // Verify deterministic ordering: first inserted should come first.
    EXPECT_EQ(ctx1.items[0].text, "cat alpha");
    EXPECT_EQ(ctx1.items[1].text, "cat beta");

    // Repeat query — same order.
    auto ctx2 = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx2.items.size(), 2u);
    EXPECT_EQ(ctx2.items[0].text, "cat alpha");
    EXPECT_EQ(ctx2.items[1].text, "cat beta");
}

TEST_F(MemoryRetrieverTest, DeterministicOrderAfterReopen) {
    auto path = createTestDb();

    // Open, add records, close.
    {
        auto storage = openStorageAt(path);
        createRecord(*storage, "rec-1", "test one");
        createRecord(*storage, "rec-2", "test two");
    }

    // Reopen and verify order.
    {
        auto storage = openStorageAt(path);
        auto ctx = doRetrieve(*storage, "test");
        ASSERT_EQ(ctx.items.size(), 2u);
        EXPECT_EQ(ctx.items[0].text, "test one");
        EXPECT_EQ(ctx.items[1].text, "test two");
    }
}
```

**SQL:** `ORDER BY rank, r.rowid` — когда BM25 scores равны, используется rowid (порядок вставки).

---

## 4. Результат теста после повторного открытия базы

**Тест:** `DeterministicOrderAfterReopen`

```
[ RUN      ] MemoryRetrieverTest.DeterministicOrderAfterReopen
[       OK ] MemoryRetrieverTest.DeterministicOrderAfterReopen (2 ms)
```

**Результат:** Порядок записей идентичен после закрытия и повторного открытия базы. rowid обеспечивает стабильный tie-breaker.

---

## 5. Результаты естественных русскоязычных запросов

**Тест:** `NaturalRussianQueryFindsRecord`

```
[ RUN      ] MemoryRetrieverTest.NaturalRussianQueryFindsRecord
[       OK ] MemoryRetrieverTest.NaturalRussianQueryFindsRecord (1 ms)
```

**Память:** «Пользователь предпочитает кофе латте без сахара»  
**Запрос:** «кофе латте»  
**Результат:** Запись найдена (FTS5 ищет по отдельным термам с implicit AND).

**Безопасность FTS-запроса:**

```
[ RUN      ] MemoryRetrieverTest.FtsQuerySafety
[       OK ] MemoryRetrieverTest.FtsQuerySafety (2 ms)
```

Проверены специальные последовательности:
- `cat "quote"` — кавычки
- `cat (bracket)` — скобки
- `cat - dash` — дефисы
- `cat AND mat` — операторы AND/OR/NOT
- `cat*` — звёздочки
- `NEAR(cat, mat)` — NEAR
- `cat; DROP TABLE memory_records;--` — SQL-инъекции
- `cat' OR '1'='1` — SQL-инъекции
- `cat\backslash` — обратные слэши
- `cat\000null` — null-байты
- `cat\ntab\nmat` — переносы строк

Все запросы выполнены без ошибок.

---

## 6. Семантика и тесты max_context_chars

### Семантика

`max_context_chars` ограничивает **весь content** отдельного Memory Context message, включая:
- инструкцию (header)
- JSON-структуру
- кавычки и экранирование
- переносы строк
- тексты записей

**Добавляются только целые записи.** Если запись не помещается, она **не обрезается посередине** — пропускается.

### Тесты

| Тест | Описание | Статус |
|------|----------|--------|
| `BudgetRespected` | 10000 символов при budget=100 → пустое сообщение | ✅ Passed |
| `JsonParsable` | Спецсимволы `<>&"'` корректно экранируются в JSON | ✅ Passed |
| `TooLargeRecordSkipped` | 50000 символов пропускаются, маленькие записи добавляются | ✅ Passed |
| `VerySmallBudgetWithMultipleItems` | budget=50 < header → пустое сообщение | ✅ Passed |
| `MultipleItemsFitWithinBudget` | 3 короткие записи помещаются в budget=5000 | ✅ Passed |

**Фактический размер сериализованного message.content** проверяется через парсинг JSON и проверку размера.

---

## 7. Полный перечень тестов LLMMessageHandler

| # | Тест | Описание | Статус |
|---|------|----------|--------|
| 1 | `MemoryContextIsSeparateSystemMessage` | Memory Context — отдельное system-сообщение | ✅ |
| 2 | `SystemPromptPreserved` | Основной system prompt сохраняется | ✅ |
| 3 | `UserMessageNotModified` | User message не изменяется | ✅ |
| 4 | `HistoryNotMutated` | Исходная история не мутирует | ✅ |
| 5 | `EmptyRetrievalNoMessage` | Пустой retrieval не добавляет сообщение | ✅ |
| 6 | `NullRetrieverNoMessage` | Disabled/null retrieval не добавляет сообщение | ✅ |
| 7 | `MemorySerializedAsJsonData` | Память сериализуется как JSON-данные | ✅ |
| 8 | `JsonParsable` | JSON разбирается обратно | ✅ |
| 9 | `MemoryInstructionsNotCommands` | Инструкции внутри памяти не становятся LLM-командами | ✅ |
| 10 | `RetrievalErrorNoMemoryContext` | Ошибка retrieval → LLM-вызов без памяти | ✅ |
| 11 | `RetrievalErrorDoesNotMaskLlmError` | Ошибка retrieval не маскирует ошибку LLM | ✅ |
| 12 | `BudgetRespected` | Бюджет соблюдается | ✅ |
| 13 | `RetrievalNoWrites` | Retrieval не производит записей | ✅ |
| 14 | `NoEmbeddingClient` | EmbeddingClient не создаётся (compile-time check) | ✅ |
| 15 | `MultipleItemsFitWithinBudget` | Несколько записей помещаются в budget | ✅ |
| 16 | `TooLargeRecordSkipped` | Слишком большая запись пропускается | ✅ |
| 17 | `VerySmallBudgetWithMultipleItems` | Очень маленький бюджет | ✅ |

---

## 8. Решение по sensitivity

### Политика

- **Confidential** — **НИКОГДА** не отправляется в LLM. Фильтрация на уровне SQL:
  ```sql
  AND r.sensitivity != 'Confidential'
  ```
- **Ordinary** — разрешено.
- **Personal** — разрешено.

### Обоснование

Это минимальное безопасное правило. Confidential данные могут содержать пароли, ключи, персональные данные. Исключение на уровне SQL гарантирует, что данные никогда не достигнут C++ уровня.

### Будущее

Возможна конфигурируемая allowlist через конфигурационный файл.

### Тесты

| Тест | Описание | Статус |
|------|----------|--------|
| `ConfidentialRecordsExcluded` | Confidential записи не возвращаются | ✅ |
| `PersonalRecordsIncluded` | Personal записи возвращаются | ✅ |

---

## 9. Команды подготовки отдельной E2E-базы

```bash
# 1. Создать отдельную директорию
mkdir -p /tmp/raya-e2e

# 2. Инициализировать базу (применяет миграции)
./memory_e2e init /tmp/raya-e2e/test.db

# 3. Добавить запись
./memory_e2e add /tmp/raya-e2e/test.db \
  "Пользователь предпочитает кофе латте без сахара" \
  preference ordinary

# 4. Выполнить read-only retrieval
./memory_e2e retrieve /tmp/raya-e2e/test.db "кофе" 5

# 5. Подсчитать записи
./memory_e2e count /tmp/raya-e2e/test.db

# 6. Очистка
rm -rf /tmp/raya-e2e
```

**Безопасность:**
- Не используется raw SQL
- Не обращается к пользовательской базе по умолчанию
- Не печатает содержимое памяти в лог

---

## 10. Инструкция ручного smoke test

Полная инструкция доступна в файле `E2E_MEMORY_GUIDE.md`.

**Краткий сценарий:**

1. Создать отдельную E2E-директорию
2. Настроить отдельный путь Memory DB
3. Включить retrieval
4. Добавить запись «Пользователь предпочитает кофе латте без сахара»
5. Проверить её операторским read-only retrieval
6. Запустить приложение
7. Спросить: «Какой кофе я предпочитаю?»
8. Подтвердить наличие результата retrieval (по количеству, не по содержимому)
9. Перезапустить приложение и повторить запрос
10. Отключить retrieval и подтвердить отсутствие Memory Context
11. Удалить E2E-директорию

**Сетевой smoke test НЕ включается в CTest и НЕ запускается автоматически.**

---

## 11. Список изменённых файлов

| Файл | Изменение |
|------|-----------|
| `include/core/LLMMessageHandler.h` | Constructor: `memoryRetriever_` — mandatory reference |
| `src/LLMMessageHandler.cpp` | `buildMemoryContextMessage()` — incremental budget checks |
| `include/core/memory/sqlite/MemoryStorage.h` | `retriever()` returns `IMemoryRetriever&` |
| `src/memory/sqlite/MemoryStorage.cpp` | Factory: `unique_ptr` retriever |
| `src/memory/sqlite/SqliteMemoryRetriever.cpp` | Sensitivity filter removed from SQL (already present) |
| `src/main.cpp` | Composition root: pass reference directly |
| `tests/memory/MemoryRetrieverTests.cpp` | Deterministic ordering tests, FTS safety, sensitivity |
| `tests/memory/MemoryLLMHandlerTests.cpp` | 17 LLM handler integration tests (NEW) |
| `src/memory_e2e.cpp` | E2E CLI utility (NEW) |
| `CMakeLists.txt` | Added `memory_llm_handler_tests`, `memory_e2e` |
| `E2E_MEMORY_GUIDE.md` | Operator guide (NEW) |

---

## 12. Команды clean build и CTest

```bash
cd build
rm -rf *
cmake ..
make -j$(nproc)
ctest --output-on-failure
```

**Результат:**
```
Test project /home/udius/Raya/build
    Start 1: memory_storage_tests
1/4 Test #1: memory_storage_tests ............. Passed    0.06 sec
    Start 2: memory_integration_tests
2/4 Test #2: memory_integration_tests ......... Passed    0.03 sec
    Start 3: memory_retriever_tests
3/4 Test #3: memory_retriever_tests ........... Passed    0.05 sec
    Start 4: memory_llm_handler_tests
4/4 Test #4: memory_llm_handler_tests ......... Passed    0.01 sec

100% tests passed, 0 tests failed out of 4
```

---

## 13. Число CTest entries и GoogleTest cases

| Metric | Count |
|--------|-------|
| **CTest entries** | **4** |
| **GoogleTest test cases** | **86** |

Разбивка по тестам:
- `memory_storage_tests`: **27** test cases
- `memory_integration_tests`: **15** test cases
- `memory_retriever_tests`: **27** test cases
- `memory_llm_handler_tests`: **17** test cases

---

## 14. Подтверждение отсутствия автоматических записей

**Подтверждено:**
- Retrieval — **read-only** операция.
- `SqliteMemoryRetriever::retrieve()` не вызывает `sqlite3_exec()` для INSERT/UPDATE/DELETE.
- `buildMemoryContextMessage()` только сериализует данные, не модифицирует базу.
- Тест `RetrievalNoWrites` проверяет, что состояние retriever не меняется после retrieval.

---

## 15. Подтверждение отсутствия вызовов EmbeddingClient

**Подтверждено:**
- `LLMMessageHandler` **НЕ создаёт** и **НЕ вызывает** `EmbeddingClient`.
- Constructor `LLMMessageHandler` не принимает `EmbeddingClient`.
- Класс не имеет члена для `EmbeddingClient`.
- Тест `NoEmbeddingClient` — compile-time check (проверка отсутствия зависимости).

**Важно:** `EmbeddingClient` используется только в `WorkingMemory` для self-model, но **не** в memory retrieval pipeline.

---

## Границы (что НЕ реализовано)

Согласно требованиям, НЕ реализовано:
- ❌ Автоматическое извлечение воспоминаний
- ❌ Автоматическое сохранение сообщений
- ❌ Embeddings (для retrieval)
- ❌ Семантический поиск (только лексический FTS5)
- ❌ LLM-reranking
- ❌ Обновление памяти во время retrieval
- ❌ Фоновая индексация

Все эти функции находятся за пределами текущей задачи.
