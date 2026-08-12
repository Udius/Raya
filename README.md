__ENG__

The tasks, goals, and philosophy are described below. But this does not mean that everything described below has already been implemented.

The central task

Develop an empathic AI interlocutor that mimics human behavior so profoundly that it becomes difficult to distinguish it from a human. This is based not just on processing requests, but on a stable personality capable of reflection, learning and adapting to the interlocutor. The main criterion is not the accuracy of the answer, but its naturalness and emotional resonance.

🛠 The philosophy of development
1. Encapsulation and modularity
Each module (RAG, Working Memory, Self-Model, Tool Registry, etc.) is an independent brick that can be improved or completely replaced without rewriting the entire system. This gives you the flexibility to experiment and iterate quickly.
2. Quality over quantity
It is much more useful to implement one deep and well-established feature than a dozen raw ones. Stubs and simplified implementations are allowed in the code base — they will be finalized in the next iterations. Phasing is the key principle.
3. Extensibility and readability of the code
The code should be easy to read and easily adapt to new modules. Moderate comments, naming, folder structure - everything should serve this purpose.

🔬 Architectural Modules (Rai core, target for v1.0)
• Agent Core, an orchestrator that manages the dialog, calls modules, and determines when to run what. He is also responsible for communication with LLM.
• Working Memory is a dynamic layer "here and now". It stores the user's current intention, the emotional background of the dialogue, unfinished promises, the "mental image" of the interlocutor and the tactical plan of the Rai. It is updated after each message and affects the formation of the prompt.
• Self-Model — a long-term profile of Rai's personality. These are her beliefs, global goals, interests, and current "state of mind." Responsible for the consistency of character in long dialogues.
• RAG memory is a system of long—term storage of facts with search by meaning. It allows Paradise to "recall" important details from the depths of history, as well as summarize and compress old information to save context.
• Tools - external functions that Paradise can call (for example, getting time). They are encapsulated and easily expanded.
• The prompting engine is a system that compiles the state of all modules into a text that is sent to LLM. This is the main lever for controlling the behavior of the model.

🐞 Logging and debugging
We have two information output channels that must be implemented synchronously:
• ILogger — for technical debugging (errors, timings, system status).
• UserOutput — for analyzing the behavior of the Rai (which memory fields have been filled, which intention has been recognized, which prompt has gone into the model). This conclusion helps to check whether Raya really thinks the way we intended.

🧠 Accumulation and use of experience
• Raya is designed as a multi-user system. This means that she knows how to conduct a dialogue with hundreds of people sequentially (switching between dialogues), remembering the context she needs from each dialogue.
• At the same time, Raya does not just isolate the experience of each user. Her global personality (Self-Model) and RAG memory can be used to transfer knowledge between dialogues. By communicating with different people, Raya can enrich her "worldview" and become smarter for all her interlocutors.
 
The Memory Record is a self–contained semantic unit of Rai experience that can be extracted and understood without necessarily reading the original message.
Internal stable UUID. It does not depend on Telegram, the text, or the message identifier.

__RU__

Ниже описаны поставленные задачи, цели и философия. Но это не означает, что всё из ниже описанного уже реализовано

Центральная задача

Разработать эмпатичного ИИ-собеседника, который имитирует человеческое поведение настолько глубоко, что его становится трудно отличить от человека. В основе этого лежит не просто обработка запросов, а устойчивая личность, способная к рефлексии, обучению и адаптации к собеседнику. Главный критерий — не точность ответа, а его естественность и эмоциональный резонанс.

🛠 Философия разработки
1.	Инкапсуляция и модульность
Каждый модуль (RAG, Working Memory, Self-Model, Tool Registry и т.д.) — это независимый кирпич, который можно улучшать или полностью заменить, не переписывая всю систему. Это даёт гибкость для экспериментов и быстрых итераций.
2.	Качество над количеством
Гораздо полезнее реализовать одну глубокую и отлаженную фичу, чем десяток сырых. В кодовой базе допустимы заглушки и упрощённые реализации — они будут дорабатываться в следующих итерациях. Поэтапность — ключевой принцип.
3.	Расширяемость и читаемость кода
Код должен быть легко читаемым и легко адаптироваться под новые модули. Умеренные комментарии, нейминги, структура папок - всё должно служить этой цели.

🔬 Архитектурные модули (ядро Раи, цель для v1.0)
•	Ядро агента (Agent Core) — оркестратор, который управляет диалогом, вызывает модули и определяет, когда что запускать. Он же отвечает за коммуникацию с LLM.
•	Рабочая память (Working Memory) — динамический слой "здесь и сейчас". Хранит текущее намерение пользователя, эмоциональный фон диалога, незавершённые обещания, "мысленный образ" собеседника и тактический план Раи. Обновляется после каждого сообщения и влияет на формирование промпта.
•	Модель себя (Self-Model) — долгосрочный профиль личности Раи. Это её убеждения, глобальные цели, интересы и текущее "состояние души". Отвечает за консистентность характера на длительных диалогах.
•	RAG-память — система долгосрочного хранения фактов с поиском по смыслу. Позволяет Рае "вспоминать" важные детали из глубины истории, а также обобщать и сжимать старую информацию для экономии контекста.
•	Инструменты (Tools) — внешние функции, которые Рая может вызывать (например, получение времени). Инкапсулированы и легко расширяются.
•	Движок промптинга — система, которая компилирует состояние всех модулей в текст, который отправляется LLM. Это главный рычаг управления поведением модели.

🐞 Логирование и отладка
У нас два канала вывода информации, которые должны быть реализованы синхронно:
•	ILogger — для технической отладки (ошибки, тайминги, состояние системы).
•	UserOutput — для анализа поведения Раи (какие поля памяти заполнились, какая интенция распознана, какой промпт ушёл в модель). Этот вывод помогает проверять, действительно ли Рая мыслит так, как мы задумали.

🧠 Накопление и использование опыта
•	Рая проектируется как многопользовательская система. Это означает, что она умеет вести диалог с сотнями людей последовательно (переключаясь между диалогами), помня нужный ей контекст из каждого диалога.
•	При этом Рая не просто изолирует опыт каждого пользователя. Её глобальная личность (Self-Model) и RAG-память могут использоваться для передачи знаний между диалогами. Общаясь с разными людьми, Рая может обогащать своё "мировоззрение" и становиться умнее для всех своих собеседников.
 
Memory Record – самодостаточная семантическая единица опыта Раи, которую можно извлечь и понять без обязательного чтения исходного сообщения.
Внутренний стабильный UUID. Он не зависит от Telegram, текста или идентификатора сообщения.
