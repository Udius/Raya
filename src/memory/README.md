# Memory

Подсистема долговременной памяти агента. На данном этапе реализовано доменное
ядро и публичные контракты модуля.

## Назначение модуля

Memory отвечает за хранение фактов, событий, предпочтений, отношений и выводов
агента, связывание воспоминаний с источниками и сущностями, замену устаревших
воспоминаний новыми, отзыв недостоверных воспоминаний, а также поиск и
подготовку памяти для агента.

На первом этапе реализуются только доменные типы, интерфейсы хранилищ и главный
фасад. База данных, retrieval, extraction и интеграция с агентом намеренно
отложены.

## Ответственность файлов

| Файл | Ответственность |
| --- | --- |
| `MemoryTypes.h` | Идентификаторы, перечисления, временные типы, `MemoryError`, `MemoryResult<T>` и специализация `MemoryResult<void>`. |
| `MemoryRecord.h` / `MemoryRecord.cpp` | Класс `MemoryRecord` — запись памяти с фабричным методом `create()`, инвариантами и доменными операциями изменения статуса. |
| `MemoryEvidence.h` | Структура `MemoryEvidence` — источник, на основании которого появилась запись. |
| `MemoryLinks.h` | `MemoryEntityLink` и `MemoryLink` (с фабрикой `create()`, валидирующей self-link). |
| `IMemoryRecordRepository.h` | Абстрактный интерфейс репозитория записей памяти. |
| `IMemoryEvidenceRepository.h` | Абстрактный интерфейс репозитория источников. |
| `IMemoryEntityLinkRepository.h` | Абстрактный интерфейс репозитория связей «память — сущность». |
| `IMemoryLinkRepository.h` | Абстрактный интерфейс репозитория связей «память — память». |
| `MemoryFacade.h` / `MemoryFacade.cpp` | Главный фасад модуля: координирует репозитории и доменные правила. |
| `README.md` | Документация модуля. |

## Публичная роль MemoryFacade

`MemoryFacade` — единственная публичная точка входа в модуль памяти. Он принимает
через конструктор ссылки на четыре репозитория и реализует операции:
`createMemory`, `getMemory`, `addEvidence`, `linkEntity`, `linkMemories`,
`retractMemory`, `archiveMemory`, `supersedeMemory`.

## Почему MemoryFacade не хранит данные самостоятельно

Фасад только координирует репозитории и применяет доменные правила. Хранение
делегировано интерфейсам `IMemory*Repository`, конкретные реализации которых
появятся на этапе storage. Это сохраняет модуль инкапсулированным и тестируемым,
а доменную логику — независимой от способа персистентности.

## SQLite storage (этап 2)

### Назначение

Инфраструктурный слой постоянного хранения Memory на SQLite. Обеспечивает
персистентность записей памяти, связей, evidence и entity-links между запусками
приложения. Не подключён к рабочему приложению — используется только через
репозитории и тесты.

### Требуемый Ubuntu-пакет

```bash
sudo apt install libsqlite3-dev
```

### Структура файлов SQLite-слоя

| Файл | Ответственность |
| --- | --- |
| `sqlite/SqliteDatabase.h` / `.cpp` | RAII-владелец `sqlite3*`, pragma-конфигурация, транзакции. |
| `sqlite/SqliteStatement.h` | RAII-обёртка над `sqlite3_stmt*`. |
| `sqlite/SqliteConverters.h` | Централизованные конвертеры: enum ↔ text, timestamp ↔ int64 ms, optional/null bind/column. |
| `sqlite/Migrations.h` / `.cpp` | Список зарегистрированных миграций (version, name, SQL). |
| `sqlite/MigrationRunner.h` / `.cpp` | Применение миграций: транзакционно, идемпотентно, с проверкой версии. |
| `sqlite/SqliteMemoryRecordRepository.h` / `.cpp` | Реализация `IMemoryRecordRepository` на SQLite. |
| `sqlite/SqliteMemoryEvidenceRepository.h` / `.cpp` | Реализация `IMemoryEvidenceRepository`. |
| `sqlite/SqliteMemoryEntityLinkRepository.h` / `.cpp` | Реализация `IMemoryEntityLinkRepository`. |
| `sqlite/SqliteMemoryLinkRepository.h` / `.cpp` | Реализация `IMemoryLinkRepository`. |
| `sqlite/SqliteMemoryEmbeddingRepository.h` / `.cpp` | Реализация `IMemoryEmbeddingRepository` — хранит embedding-векторы как BLOB (3072 float = 12288 байт) в таблице `memory_embeddings`. |
| `EmbeddingService.h` / `EmbeddingService.cpp` | Мост между `EmbeddingClient` и `IMemoryEmbeddingRepository`: генерация и сохранение embedding. |
| `IMemoryEmbeddingRepository.h` | Абстрактный интерфейс репозитория embedding-векторов (`saveEmbedding`, `findEmbedding`). |

### Схема базы данных

**Таблица `memory_records`:**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `id` | TEXT | PRIMARY KEY NOT NULL |
| `kind` | TEXT | NOT NULL, CHECK (8 значений) |
| `origin` | TEXT | NOT NULL, CHECK (5 значений) |
| `status` | TEXT | NOT NULL, CHECK (4 значения) |
| `text` | TEXT | NOT NULL |
| `confidence` | REAL | NOT NULL, CHECK [0, 1] |
| `importance` | REAL | NOT NULL, CHECK [0, 1] |
| `sensitivity` | TEXT | NOT NULL, CHECK (3 значения) |
| `created_at` | INTEGER | NOT NULL |
| `updated_at` | INTEGER | NOT NULL |
| `temporal_start` | INTEGER | nullable |
| `temporal_end` | INTEGER | nullable |
| `temporal_precision` | TEXT | nullable, CHECK (6 значений) |
| `attributes_json` | TEXT | NOT NULL |
| `schema_version` | INTEGER | NOT NULL, CHECK > 0 |

CHECK: `created_at <= updated_at`, `temporal_end >= temporal_start` (если оба не NULL).

Индексы: `idx_memory_records_status`, `idx_memory_records_kind`.

**Таблица `memory_links` (направленные связи):**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `from_id` | TEXT | NOT NULL, FK → memory_records(id) ON DELETE CASCADE |
| `to_id` | TEXT | NOT NULL, FK → memory_records(id) ON DELETE CASCADE |
| `type` | TEXT | NOT NULL, CHECK (6 значений) |

PRIMARY KEY: `(from_id, to_id, type)`. CHECK: `from_id != to_id`.
Индексы: `idx_memory_links_from`, `idx_memory_links_to`.

**Таблица `memory_entity_links`:**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `memory_id` | TEXT | NOT NULL, FK → memory_records(id) ON DELETE CASCADE |
| `entity_id` | TEXT | NOT NULL |
| `role` | TEXT | NOT NULL, CHECK (5 значений) |

PRIMARY KEY: `(memory_id, entity_id, role)`.
Индексы: `idx_memory_entity_links_memory`, `idx_memory_entity_links_entity`.
Нет FK на entity_id — отдельной таблицы сущностей не существует.

**Таблица `memory_evidence`:**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `id` | TEXT | PRIMARY KEY NOT NULL |
| `memory_id` | TEXT | NOT NULL, FK → memory_records(id) ON DELETE CASCADE |
| `type` | TEXT | NOT NULL, CHECK (5 значений) |
| `source_ref` | TEXT | NOT NULL |
| `excerpt` | TEXT | nullable |
| `created_at` | INTEGER | NOT NULL |

Индекс: `idx_memory_evidence_memory`.

**Таблица `memory_embeddings`:**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `memory_id` | TEXT | PRIMARY KEY NOT NULL, FK → memory_records(id) ON DELETE CASCADE |
| `embedding` | BLOB | NOT NULL, ровно 12288 байт (3072 × sizeof(float)) |

Сервис embeddings генерирует вектор через `EmbeddingClient` и сохраняет его в этой таблице. Каскадное удаление обеспечивает согласованность: при удалении записи памяти её embedding удаляется автоматически.

**Таблица `schema_migrations`:**

| Колонна | Тип | Ограничения |
| --- | --- | --- |
| `version` | INTEGER | PRIMARY KEY NOT NULL |
| `name` | TEXT | NOT NULL |
| `applied_at` | INTEGER | NOT NULL |

### Формат данных

- **Идентификаторы:** TEXT (исходное строковое значение).
- **Enum:** TEXT со стабильными текстовыми значениями (не порядковые номера).
- **Timestamps:** INTEGER — Unix time в миллисекундах UTC.
- **Optional/null:** NULL в SQLite, `std::nullopt` в C++.
- **Bool:** не используется в текущей схеме.

### Правила внешних ключей и политика удаления

- `foreign_keys = ON` включается при открытии базы.
- Все FK используют `ON DELETE CASCADE`: удаление записи памяти автоматически
  удаляет связанные links, entity-links и evidence. Это предотвращает
  orphaned-записи.
- Нет FK на таблицу сущностей — отдельной таблицы сущностей нет.

### Механизм миграций

1. Служебная таблица `schema_migrations` создаётся в migration 001.
2. Каждая миграция: номер версии, имя, SQL.
3. Миграции применяются в порядке возрастания версии.
4. Каждая миграция выполняется транзакционно.
5. Повторный запуск безопасен — применённые миграции пропускаются.
6. Если версия базы новее поддерживаемой — открытие завершается с ошибкой.
7. Миграции хранятся как SQL-строки в `Migrations.cpp` (не зависят от рабочей директории).
8. Migration 001 создаёт начальную схему.
9. Migration 002 добавляет триггер `trg_memory_records_text_not_empty`,
   запрещающий запись пустого (или состоящего только из пробелов) `text`.
   SQLite не умеет `ALTER TABLE ADD CHECK`, поэтому используется
   `BEFORE INSERT` триггер; он также срабатывает для UPSERT
   (`INSERT ... ON CONFLICT DO UPDATE`).
10. Migration 005 создаёт таблицу `memory_embeddings` для хранения
    embedding-векторов: `CREATE TABLE memory_embeddings (memory_id TEXT PRIMARY KEY, embedding BLOB NOT NULL, FOREIGN KEY (memory_id) REFERENCES memory_records(id) ON DELETE CASCADE)`.

### Способ создания репозиториев

```cpp
memory::sqlite::Database db("/path/to/memory.db");
auto migResult = memory::sqlite::runMigrations(db);

memory::sqlite::SqliteMemoryRecordRepository     recordRepo(db);
memory::sqlite::SqliteMemoryEvidenceRepository   evidenceRepo(db);
memory::sqlite::SqliteMemoryEntityLinkRepository entityLinkRepo(db);
memory::sqlite::SqliteMemoryLinkRepository       linkRepo(db);
```

Все четыре репозитория разделяют одно соединение. Сериализация доступа
обеспечивается `busy_timeout = 5000` и последовательным выполнением.
Код не объявляется потокобезопасным без внешней синхронизации.

### Команды сборки и тестов

```bash
# Сборка target memory
make -j$(nproc) memory

# Сборка тестов
make -j$(nproc) memory_storage_tests memory_integration_tests memory_retriever_tests retrieval_engine_tests

# Запуск всех тестов памяти
ctest -R memory --output-on-failure
# или напрямую:
./memory_storage_tests
./memory_integration_tests
./memory_retriever_tests
./retrieval_engine_tests
```

### Характеристики текущей версии

- `supersedeMemory()` **атомарна** — все три записи (replacement, link, updateStatus) выполняются в одной транзакции через `TransactionRunner`, внедрённый в фасад.
- `readRecord()` защитно отклоняет строки с пустым или whitespace-only `text` (возвращает `RepositoryFailure`), чтобы не восстанавливать некорректный объект.
- Нет потокобезопасности — требуется внешняя синхронизация для параллельного доступа.
- Не подключён к `AgentMainLoop` или `LLMMessageHandler`.
- Нет удаления записей через интерфейс репозитория (только cascade через SQL).
- `save()` использует UPSERT (`INSERT ... ON CONFLICT(id) DO UPDATE`) — повторное сохранение с тем же PK выполняет in-place UPDATE, не удаляя каскадно дочерние связи (links, evidence, entity-links). `created_at` намеренно исключён из update-set (иммутабелен).
- Триггер (migration 002) запрещает запись пустого `text` на уровне БД на этапе вставки, но не полагаться исключительно на него — `readRecord()` выполняет дополнительную defensive проверку.
- `INSERT OR REPLACE` не используется для `memory_records` — только UPSERT, сохраняющий дочерние записи.

## Интеграция в приложение (этап 3)

### Конфигурация пути к БД

Путь к файлу SQLite-базы Memory задаётся в `config.toml`:

```toml
[memory]
db_path = "./data/memory.db"
```

По умолчанию: `./data/memory.db`. Относительный путь интерпретируется относительно
текущей рабочей директории процесса (CWD). Директория создаётся автоматически при открытии.

Неявный fallback на in-memory БД отсутствует — ошибка открытия или миграции
прерывает запуск приложения с понятным сообщением.
Сообщения об ошибках не содержат секреты, SQL-дампы или содержимое воспоминаний.

### Composition root

Сборка стека Memory происходит в `main.cpp`:

```cpp
// Инициализация EmbeddingClient (опционально).
std::shared_ptr<EmbeddingClient> embeddingClient;
if (!cfg.additional_llm.embedding_endpoint.empty()) {
    embeddingClient = std::make_shared<EmbeddingClient>(embEndpoint);
}

auto memoryStorageRes = memory::sqlite::MemoryStorage::open(
    cfg.memory.db_path,
    embeddingClient,
    cfg.memory.retrieval.alpha,
    cfg.memory.retrieval.top_k_vector
);
if (!memoryStorageRes.ok()) {
    logger->error("Failed to initialize Memory storage: "
                  + memoryStorageRes.error().message);
    return 1;
}
auto& memoryFacade = memoryStorageRes.value()->facade();
```

**Порядок инициализации** внутри `MemoryStorage::open()`:
1. Создание родительской директории, если необходимо.
2. Открытие `Database` (SQLite-соединение) — применяются PRAGMA.
3. Запуск `MigrationRunner` — все миграции применяются в порядке возрастания версий.
4. Создание четырёх SQLite-репозиториев (получают ссылку на `Database`).
5. Создание `SqliteMemoryEmbeddingRepository` (если embeddingClient предоставлен).
6. Создание `EmbeddingService` (если embeddingClient предоставлен) — мост между клиентом и репозиторием.
7. Создание `MemoryFacade` (получает ссылки на репозитории, `TransactionRunner` и `EmbeddingService`).
8. Создание `SqliteRetrievalEngine` (гибридный поиск: FTS5 + cosine similarity).

**Порядок времени жизни (RAII):**
1. `Database` (соединение) — создаётся первым, уничтожается последним (`db_` — первый член класса).
2. Четыре SQLite-репозитория — владеют ссылкой на `Database`.
3. `MemoryFacade` — владеет ссылками на репозитории и `TransactionRunner`.

Все репозитории используют одно соединение. Транзакции покрывают все операции фасада.
База живёт дольше репозиториев, prepared statements и фасада.

### Транзакции и атомарность составных операций

Реализован механизм выполнения callback внутри транзакции:

- **`Transaction`** — RAII-guard: BEGIN в конструкторе, COMMIT/ROLLBACK в деструкторе.
- **`runInTransaction(db, fn)`** — выполняет `fn()` внутри транзакции:
  - `fn` возвращает `MemoryResult<void>`
  - При успехе → COMMIT
  - При ошибке → ROLLBACK, ошибка возвращается
  - При исключении → ROLLBACK через ~Transaction(), исключение пробрасывается
- **`TransactionRunner`** (тип `std::function<MemoryResult<void>(TransactionCallback)>`) — внедряется в `MemoryFacade` при создании через `MemoryStorage`.

**Атомарные операции фасада:**
- `supersedeMemory()` — все три записи (save replacement, save link, updateStatus) выполняются в одной транзакции. Чтение и валидация — вне транзакции, запись — внутри.
- `retractMemory()` и `archiveMemory()` — одиночные операции `updateStatus`, атомарны на уровне SQL.
- `createMemory()`, `addEvidence()`, `linkEntity()`, `linkMemories()` — одиночные writes.

Гарантии:
- `BEGIN` до первого изменения.
- `COMMIT` только после успешного завершения всей операции.
- `ROLLBACK` при ошибке или исключении через RAII (деструктор `Transaction`).
- После rollback соединение пригодно для дальнейшей работы.
- Составные операции, выполняемые через `TransactionRunner`, не используют вложенные транзакции.
- Исходная ошибка операции не заменяется ошибкой rollback.

### Применяемые SQLite PRAGMA

Настройки применяются централизованно в `Database::configurePragmas()` при открытии каждого соединения:

- `PRAGMA foreign_keys = ON;` — контроль внешних ключей.
- `PRAGMA busy_timeout = 5000;` — 5 секунд ожидания при блокировке.
- `PRAGMA journal_mode = WAL;` — Write-Ahead Logging для файловых баз.

PRAGMA не размазаны по репозиториям и не меняются без технической необходимости.

## Векторный поиск (Retrieval)

### Архитектура

```
EmbeddingClient (HTTP-клиент к embedding-сервису)
    ↓ embed(text) → vector<float>
EmbeddingService (мост)
    ↓ generateAndStore(memoryId, text)
IMemoryEmbeddingRepository (интерфейс)
    ↓ saveEmbedding(memoryId, embedding)
SqliteMemoryEmbeddingRepository (SQLite-реализация)
    ↓ INSERT INTO memory_embeddings (memory_id, BLOB)
```

### Гибридный поиск

`SqliteRetrievalEngine` реализует гибридный retrieval, объединяя два канала:

1. **Лексический канал (FTS5):** полнотекстовый поиск по `memory_records_fts` с ранжированием FTS5 rank. Применяется политика доступа (OwnerOnly + SharedKnowledge).
2. **Семантический канал:** генерация embedding запроса через `EmbeddingService` → cosine similarity со всеми активными embedding → top-K по sim.

**Мержинг:**
- Кандидаты из обоих каналов объединяются по `memory_id`.
- scores нормализуются через min-max normalization.
- Гибридный score: `alpha * lexical_score + (1 - alpha) * semantic_score`.
- Режим определяется автоматически: `Hybrid` / `LexicalOnly` / `SemanticOnly` / `EmptyQuery` / `Unavailable`.

**Конфигурация:**

| Параметр | Тип | По умолчанию | Описание |
| --- | --- | --- | --- |
| `memory.retrieval.alpha` | double | 0.5 | Вес лексического канала [0, 1]. 0 = только семантика, 1 = только лексика. |
| `memory.retrieval.top_k_vector` | int | 30 | Количество семантических кандидатов для рассмотрения. |

В `config.toml`:

```toml
[memory.retrieval]
enabled = true
max_results = 5
max_context_chars = 4000
alpha = 0.5
top_k_vector = 30
```

### Graceful degradation

- Если `EmbeddingClient` не настроен → режим `LexicalOnly` (только FTS5).
- Если генерация embedding падает с ошибкой → fallback в `LexicalOnly`.
- Если FTS5 недоступна → режим `Unavailable`.
- Embedding является опциональным: запись сохраняется даже если генерация embedding не удалась.

## Что намеренно не реализовано

- LLM-вызовы и извлечение памяти из сообщений (extraction).
- Потокобезопасность — требует внешней синхронизации.
- Автоматическое сохранение диалогов как воспоминаний.
- Автоматическое извлечение фактов из сообщений.
- Пагинация и cursor-based retrieval.
- Приоритизация и decay-функции для устаревания воспоминаний.

## Текущее состояние интеграции с агентом

Memory Storage **полностью инициализируется** в `main.cpp` как инфраструктура приложения,
`RetrievalEngine` подключён к `LLMMessageHandler` через `IMemoryRetriever*`,
но **не подключён к обработке сообщений** и **не влияет на ответы Раи**:

- Факты из диалога автоматически не извлекаются.
- Сообщения автоматически не сохраняются как воспоминания.
- Retrieval перед ответом не выполняется (retrieverPtr может быть nullptr).
- Воспоминания не добавляются в контекст LLM.
- `MemoryFacade` не передан в `LLMMessageHandler`.

## Направление дальнейшего развития

1. **Extraction** — извлечение воспоминаний из сообщений и взаимодействий.
2. **Полная интеграция retrieval** — вызов гибридного поиска перед ответом LLM, добавление контекста в prompt.
3. **Интеграция с агентом** — подключение к `AgentMainLoop`/`LLMMessageHandler`.
4. **Автоматическое сохранение диалогов**.
5. **Потокобезопасность** — внешняя синхронизация для параллельного доступа.
6. **Приоритизация** — decay-функции,重要性-Weighting, temporal relevance.
