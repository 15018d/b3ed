-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
---@meta
-- Объявления API из docs/PLUGINS.md для Lua Language Server.

---@class B3ed.Range
---@field start integer Первое байтовое смещение UTF-8, с нуля.
---@field finish integer Смещение сразу после диапазона.

---@class B3ed.Selection : B3ed.Range
---@field anchor integer Байтовая позиция начала выделения.
---@field head integer Байтовая позиция каретки.
---@field primary boolean Основное выделение вида.
---@field text? string Текст диапазона из снимка большого документа в пределах бюджета.

---@class B3ed.Edit : B3ed.Range
---@field text string Текст замены, включая пустую строку для удаления.

---@alias B3ed.TextStatus 'full'|'too_large'|'invalid_utf8'|'closed'
---@alias B3ed.Settings table<string, string|number|boolean|table|userdata>
---@alias B3ed.Args table<string, any>

---@class B3ed.MenuTarget
---@field source 'sidebar'|'editor' Источник действия меню.
---@field path string Путь ресурса, выбранного при открытии меню.
---@field is_directory boolean

---@class B3ed.Context
---@field target? B3ed.MenuTarget Цель действия меню; отличается от текущего документа без open_document.
---@field settings B3ed.Settings Настройки, объявленные плагином.
---@field editor_settings B3ed.Settings Настройки редактора для текущего языка.
---@field buffer? integer Идентификатор буфера, если есть документ.
---@field version? integer Версия документа при снятии снимка.
---@field view? integer Идентификатор вида или 0.
---@field path? string Путь документа. Пустая строка у безымянного буфера.
---@field language? string Идентификатор языка.
---@field text? string Полный текст снимка при text_status == 'full'.
---@field text_status? B3ed.TextStatus
---@field read_only? boolean Запрет на изменение буфера.
---@field closed? boolean
---@field selections? B3ed.Selection[] Выделения в порядке документа.
---@field selections_truncated? boolean Показана только часть выделений.

---@class B3ed.DocumentContext : B3ed.Context Контекст обработчика с исходным документом.
---@field buffer integer
---@field version integer
---@field view integer
---@field path string
---@field language string
---@field text_status B3ed.TextStatus
---@field read_only boolean
---@field closed boolean
---@field selections B3ed.Selection[]
---@field selections_truncated boolean

---@class B3ed.ChangedEvent
---@field previous_version integer
---@field version integer
---@field count integer Число объединённых изменений.
---@field cause 'edit'|'undo'|'redo'|'mixed'

---@class B3ed.CompletionEvent
---@field explicit boolean Запрос по команде пользователя.
---@field trigger string Введённый символ или пустая строка.

---@class B3ed.TaskOptions
---@field id string Идентификатор задачи в исходном буфере.

---@class B3ed.TaskSuccess<T>
---@field ok true
---@field value T Результат work, включая b3ed.null для nil.

---@class B3ed.TaskFailure
---@field ok false
---@field error string Ошибка выполнения work или преобразования результата.

---@class B3ed.PickItem
---@field id string
---@field label string
---@field detail? string
---@field hint? string
---@field disabled? boolean

---@class B3ed.PickOptions
---@field items B3ed.PickItem[]
---@field placeholder? string
---@field initial_text? string

---@class B3ed.PickAccepted
---@field cancelled false
---@field reason 'accepted'
---@field id string
---@field index integer Позиция с единицы в исходном списке.
---@field query string

---@class B3ed.PickCancelled
---@field cancelled true
---@field reason 'cancelled'|'replaced'|'busy'|'stale'
---@field query string

---@class B3ed.Panel
---@field id string
---@field title string
---@field show? boolean
---@field focus? boolean

---@class B3ed.TextPanel : B3ed.Panel
---@field text? string
---@field append? boolean

---@class B3ed.FormField
---@field id string
---@field label string
---@field text string

---@class B3ed.FormAction
---@field id string
---@field label string
---@field command string Имя локальной команды, объявленной в манифесте.
---@field disabled? boolean

---@class B3ed.Form : B3ed.Panel
---@field fields B3ed.FormField[]
---@field actions B3ed.FormAction[]
---@field message? string

---@class B3ed.Span
---@field text string
---@field style? 'normal'|'strong'|'emphasis'|'code'|'link'|'strike'

---@class B3ed.Block
---@field kind 'paragraph'|'heading'|'code'|'quote'|'list'|'rule'|'table_row'
---@field level? integer Уровень заголовка с 1 по 6.
---@field spans B3ed.Span[]
---@field cells? B3ed.Span[][] Ячейки блока table_row.
---@field source? B3ed.Range

---@class B3ed.NavigationItem
---@field label string
---@field group string
---@field source B3ed.Range

---@class B3ed.DocumentView : B3ed.Panel
---@field blocks B3ed.Block[]
---@field navigation? B3ed.NavigationItem[]

---@class B3ed.CompletionItem
---@field label string
---@field detail? string
---@field text string
---@field snippet? boolean

---@class B3ed.Completions : B3ed.Range
---@field items B3ed.CompletionItem[]

---@class B3ed.Decorations
---@field id string
---@field ranges B3ed.Range[]
---@field style? 'background'|'underline'
---@field color? 'accent'|'error'|'warning'|'info'|'hint'

---@class B3ed.FileOptions
---@field path string
---@field base? string Абсолютная база для относительного пути.
---@field timeout_ms? integer

---@class B3ed.ReadTextOptions : B3ed.FileOptions
---@field max_bytes? integer

---@class B3ed.CreateTextOptions : B3ed.FileOptions
---@field text string

---@class B3ed.ReplaceTextOptions : B3ed.CreateTextOptions
---@field expected_text string Исходный текст файла, с которым сверяется диск.

---@class B3ed.ProcessOptions
---@field argv string[]
---@field cwd string Абсолютный рабочий каталог.
---@field env? table<string, string>
---@field stdin? string
---@field max_output_bytes? integer
---@field timeout_ms? integer

---@class B3ed.HttpHeader
---@field name string
---@field value string

---@class B3ed.HttpOptions
---@field url string
---@field method? 'GET'|'HEAD'|'POST'|'PUT'|'PATCH'|'DELETE'|'OPTIONS'
---@field headers? B3ed.HttpHeader[]
---@field body? string
---@field max_response_bytes? integer
---@field timeout_ms? integer

---@class B3ed.IoError
---@field code string Машиночитаемый код операции.
---@field message string
---@field system_code integer

---@class B3ed.IoFailure
---@field ok false
---@field error B3ed.IoError

---@class B3ed.ReadSuccess
---@field ok true
---@field text string

---@class B3ed.WriteSuccess
---@field ok true
---@field publication 'complete'

---@class B3ed.WriteFailure : B3ed.IoFailure
---@field publication 'none'|'complete'|'unknown'

---@class B3ed.ProcessSuccess
---@field ok true
---@field exit_code integer Ненулевой код допустим при успешном запуске.
---@field stdout string
---@field stderr string

---@class B3ed.HttpSuccess
---@field ok true
---@field status integer Код ответа HTTP, включая 4xx и 5xx.
---@field headers B3ed.HttpHeader[]
---@field body string

---@class B3ed.Json
---@field null userdata Sentinel JSON null.
local json = {}

---Кодирует Lua-значение в компактный UTF-8 JSON.
---@param value any
---@return string
function json.encode(value) end

---Декодирует UTF-8 JSON, сохраняя различие объектов, массивов и null.
---@param text string
---@return any
function json.decode(text) end

---@param value any
---@return 'array'|'object'|'null'|'boolean'|'string'|'number'|nil
function json.type(value) end

---Помечает исходную таблицу как массив или создаёт пустой массив.
---@generic T
---@param value? T[]
---@return T[]
function json.array(value) end

---Помечает исходную таблицу как объект или создаёт пустой объект.
---@generic T
---@param value? table<string, T>
---@return table<string, T>
function json.object(value) end

---@class B3ed.API
---@field null userdata Тот же sentinel, что и json.null.
local api = {api_version = 1, json = json}

---@return string[] ids Отсортированные идентификаторы возможностей редактора.
function api.features() end

---@param id string
---@return boolean available
function api.has_feature(id) end

---Регистрирует команду из манифеста во время активации плагина.
---@param name string
---@param handler fun(ctx: B3ed.Context, args: B3ed.Args)
function api.register_command(name, handler) end

---Подписывается на событие из манифеста во время активации плагина.
---@overload fun(event: 'document_changed', handler: fun(ctx: B3ed.DocumentContext, event: B3ed.ChangedEvent))
---@overload fun(event: 'completion_requested', handler: fun(ctx: B3ed.DocumentContext, event: B3ed.CompletionEvent))
---@overload fun(event: 'document_opened'|'document_saved'|'document_closed', handler: fun(ctx: B3ed.DocumentContext))
---@param event 'startup'
---@param handler fun(ctx: B3ed.Context)
function api.on(event, handler) end

---@param text string
function api.status(text) end

---@param text string
function api.log(text) end

---Ставит в очередь правки исходной версии. Результат применяется одним шагом Undo.
---@param edits B3ed.Edit[]
function api.edit(edits) end

---@param name string Полное имя команды редактора, включая префикс plugin.*.
---@param args? B3ed.Args
function api.run_command(name, args) end

---Запускает отменяемую работу с исходным снимком. При отмене callback освобождается.
---@generic T
---@param options B3ed.TaskOptions
---@param work fun(original: B3ed.DocumentContext): T
---@param callback fun(original: B3ed.DocumentContext, result: B3ed.TaskSuccess<T>|B3ed.TaskFailure)
function api.start_task(options, work, callback) end

---@param id string
function api.cancel_task(id) end

---Уступает выполнение из work.
function api.task_yield() end

---Приостанавливает work на 1–30000 мс.
---@param milliseconds integer
function api.task_sleep(milliseconds) end

---Читает UTF-8 с диска внутри work.
---@param options B3ed.ReadTextOptions
---@return B3ed.ReadSuccess|B3ed.IoFailure
function api.read_text_file(options) end

---Создаёт новый UTF-8-файл внутри work.
---@param options B3ed.CreateTextOptions
---@return B3ed.WriteSuccess|B3ed.WriteFailure
function api.create_text_file(options) end

---Заменяет UTF-8-файл внутри work после сверки исходного текста.
---@param options B3ed.ReplaceTextOptions
---@return B3ed.WriteSuccess|B3ed.WriteFailure
function api.replace_text_file(options) end

---Запускает внешнюю программу внутри work.
---@param options B3ed.ProcessOptions
---@return B3ed.ProcessSuccess|B3ed.IoFailure
function api.run_process(options) end

---Выполняет HTTP(S)-запрос внутри work.
---@param options B3ed.HttpOptions
---@return B3ed.HttpSuccess|B3ed.IoFailure
function api.http_request(options) end

---Открывает список выбора. Callback получает исходный снимок и ответ пользователя.
---@param options B3ed.PickOptions
---@param callback fun(original: B3ed.Context, result: B3ed.PickAccepted|B3ed.PickCancelled)
function api.quick_pick(options, callback) end

---@param options B3ed.TextPanel
function api.show_panel(options) end

---@param id string Идентификатор своей панели, формы или представления.
function api.close_panel(id) end

---@param options B3ed.Form
function api.show_form(options) end

---@param options B3ed.DocumentView
function api.show_document_view(options) end

---@param options B3ed.Completions
function api.show_completions(options) end

---@param options B3ed.Decorations
function api.set_decorations(options) end

---@param id string Идентификатор своего набора декораций.
function api.clear_decorations(id) end

b3ed = api
return api
