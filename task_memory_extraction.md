# Задание: Подключение LLM к созданию воспоминаний

## Что уже есть (готово)

| Компонент | Статус | Описание |
|-----------|--------|----------|
| `MemoryExtractor` | ✅ | Класс + фабрика `createMemoryExtractor()`. Принимает LLM, facade, logger, schemaVersion, transactionRunner |
| `MemoryFacade::createMemory()` | ✅ | Сохраняет запись в БД + генерирует embedding (если подключён) |
| `MemoryFacade::addEvidence()` | ✅ | Сохраняет источник воспоминания |
| `parseFactsJSON()` | ✅ | Парсит JSON-массив с полями `text`, `confidence`, `importance`. Поле `kind` игнорируется |
| `EmbeddingService` | ✅ | Генерирует и сохраняет embedding для семантического поиска |
| `MemoryStorage` | ✅ | Composition root с `database()` и `facade()` |

## Что нужно сделать

### Шаг 1. Обновить `parseFactsJSON`

Убрать чтение/маппинг поля `kind` из JSON-парсера. Теперь LLM возвращает только:
```json
[
  { "text": "...", "confidence": 0.9, "importance": 0.7 }
]
```

Структура `ExtractedFact` в `MemoryExtractor.cpp` — убрать поле `kind`, маппинг `parseKind` — удалить.

### Шаг 2. Обновить `buildExtractionPrompt`

- Убрать из промпта запрос на категорию `kind`
- Добавить инструкцию: **"Верни ТОЛЬКО JSON-массив. Никакого другого текста."** — для защиты от LLM, который напишет "Вот мои воспоминания: ```json ... "
- Обновить пример в промпте (без `kind`)

### Шаг 3. Подключить `MemoryExtractor` из внешнего цикла

Создать метод в классе, который управляет циклом общения (пока это может быть простой вызов из существующего обработчика сообщений):

```cpp
// После получения ответа LLM:
auto result = extractor->extractAndStore(
    userMessage,
    agentResponse,
    userId
);

if (result.ok()) {
    logger->info("Extracted {} memories", result.value());
} else {
    logger->warn("Memory extraction failed: {}", result.error().message);
}
```

### Шаг 4. Передать `transactionRunner` в `createMemoryExtractor`

В месте создания экстрактора передать transaction runner из `MemoryStorage`:

```cpp
auto extractor = createMemoryExtractor(
    openAI,
    storage->facade(),
    logger,
    1,
    [db = &storage->database()](memory::TransactionCallback fn) {
        return memory::sqlite::runInTransaction(*db, std::move(fn));
    }
);
```

## Что делать с LLM, который не вернул JSON

Текущее поведение: если `parseFactsJSON` вернул пустой массив → возвращается `0` сохранённых фактов. Это корректно — LLM мог не найти ничего значимого. Но для отладки стоит добавить **warning-лог** с текстом ответа LLM.

## Итоговый пайплайн

```
LLM ответил на сообщение пользователя
  → extractAndStore(userMessage, agentResponse, userId)
    → buildExtractionPrompt() → LLM-вызов
    → parseFactsJSON() → вектор ExtractedFact
    → для каждого факта:
      → MemoryRecord::create() → валидация
      → MemoryFacade::createMemory() → save в БД + embedding
      → MemoryEvidence → save evidence
    → return savedCount
```
