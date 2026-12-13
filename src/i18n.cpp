#include "i18n.h"

#include "util.h"

#include <windows.h>

#include <map>
#include <set>

namespace ldw {

namespace {

struct Entry {
    const char * key;
    const wchar_t * en;
    const wchar_t * ru;
};

// Keep both columns in step: `--l10n-check` compares the %n placeholders.
const Entry kStrings[] = {
    // Tray, status
    {"status_loading", L"Loading %1…", L"Загружаю %1…"},
    {"status_ready", L"Ready", L"Готово"},
    {"status_recording", L"Recording…", L"Запись…"},
    {"status_recognizing", L"Recognizing…", L"Распознаю…"},
    {"status_no_model", L"%1 is not downloaded (Settings › Models)", L"%1 не скачана (Настройки › Модели)"},
    {"status_error", L"Error: %1", L"Ошибка: %1"},
    {"hint_hold", L"Hold %1 to dictate", L"Держите %1 и говорите"},
    {"hint_toggle", L"Press %1 to start, again to stop", L"%1 — начать, ещё раз — закончить"},
    {"hint_doubletap", L"Hold %1 to dictate; double-tap it for hands-free", L"Держите %1 и говорите; двойное нажатие — без рук"},
    {"ready_title", L"Live Dictate is ready", L"Live Dictate готова"},
    {"no_model_balloon", L"%1 is not downloaded. Download it in Settings › Models.",
     L"%1 не скачана. Скачайте её в Настройки › Модели."},
    {"menu_transcribe", L"&Transcribe a File…", L"&Расшифровать файл…"},
    {"menu_recordings", L"&My Recordings…", L"&Мои записи…"},
    {"menu_read_aloud", L"Read a Text File &Aloud…", L"&Прочитать текст вслух…"},
    {"menu_settings", L"&Settings…", L"&Настройки…"},
    {"menu_open_log", L"Open &Log", L"Открыть &журнал"},
    {"menu_quit", L"&Quit", L"&Выйти"},
    {"menu_download_cancel", L"Downloading %1: %2% — click to cancel", L"Скачивается %1: %2% — нажмите, чтобы отменить"},
    {"downloading_pct", L"Downloading %1: %2%", L"Скачивается %1: %2%"},
    {"downloading_model", L"Downloading %1…", L"Скачиваю %1…"},
    {"downloading_model_size", L"Downloading %1 (%2 MB)…", L"Скачиваю %1 (%2 МБ)…"},
    {"download_done", L"%1 is downloaded.", L"%1 скачана."},
    {"download_failed_title", L"%1: download failed", L"%1: не скачалась"},
    {"download_busy", L"Another model is downloading; try again when it finishes.",
     L"Сейчас скачивается другая модель; попробуйте, когда она докачается."},
    {"microphone", L"Microphone", L"Микрофон"},
    {"microphone_lost", L"The microphone was disconnected while recording; what was recorded is kept.",
     L"Микрофон отключился во время записи; записанное до этого сохранено."},
    {"recognition_failed", L"Recognition failed", L"Не удалось распознать"},
    {"cannot_insert", L"Cannot insert the text", L"Не удалось вставить текст"},
    {"elevated_title", L"The window runs as administrator", L"Окно запущено от имени администратора"},
    {"elevated_text", L"Windows does not let Live Dictate type into %1. The text is on the clipboard: press Ctrl+V.",
     L"Windows не даёт Live Dictate печатать в %1. Текст в буфере обмена: нажмите Ctrl+V."},
    // Read aloud
    {"read_aloud", L"Read aloud", L"Чтение вслух"},
    {"read_aloud_failed", L"Read aloud failed", L"Чтение вслух не удалось"},
    {"read_aloud_busy", L"Already reading a file aloud.", L"Уже читаю файл вслух."},
    {"read_aloud_starting", L"Reading aloud: starting…", L"Чтение вслух: начинаю…"},
    {"read_aloud_progress", L"Reading aloud: sentence %1 of %2", L"Чтение вслух: предложение %1 из %2"},
    {"read_aloud_saved", L"Saved %1\n%2 s of speech in %3 s.", L"Сохранено: %1\n%2 с речи за %3 с."},
    {"read_aloud_choose", L"Read a text file aloud", L"Прочитать текстовый файл вслух"},
    // Settings: common
    {"settings_title", L"Settings", L"Настройки"},
    {"tab_general", L"General", L"Основные"},
    {"tab_recognition", L"Recognition", L"Распознавание"},
    {"tab_models", L"Models", L"Модели"},
    {"tab_replacements", L"Replacements", L"Замены"},
    {"tab_recordings", L"Recordings", L"Записи"},
    {"close", L"Close", L"Закрыть"},
    // General
    {"key_label", L"Dictation key:", L"Клавиша диктовки:"},
    {"key_capture", L"Press a key to use…", L"Нажать свою клавишу…"},
    {"key_capture_prompt", L"Press the key you want (Esc cancels).", L"Нажмите нужную клавишу (Esc — отмена)."},
    {"key_capture_cancelled", L"Cancelled: the key is unchanged.", L"Отменено: клавиша прежняя."},
    {"key_captured", L"The dictation key is now %1.", L"Теперь клавиша диктовки — %1."},
    {"key_refused_types", L"%1 types text: pick a key that does not.", L"%1 печатает текст: выберите клавишу, которая не печатает."},
    {"key_refused_editing", L"%1 is needed for editing: pick another key.", L"%1 нужна для редактирования: выберите другую."},
    {"key_refused_win", L"%1 opens Start: pick another key.", L"%1 открывает «Пуск»: выберите другую."},
    {"key_refused_left_modifier", L"%1 is needed for shortcuts: use a right-hand one (Right Ctrl, Right Alt, Right Shift).",
     L"%1 нужна для сочетаний: возьмите правую (Right Ctrl, Right Alt, Right Shift)."},
    {"mode_label", L"Mode:", L"Режим:"},
    {"mode_hold", L"Hold to talk", L"Удерживать и говорить"},
    {"mode_toggle", L"Press to start, press again to stop", L"Нажать — начать, ещё раз — закончить"},
    {"mode_doubletap", L"Hold to talk, double-tap for hands-free", L"Удерживать; двойное нажатие — без рук"},
    {"mode_hold_note", L"Release the key to insert the text. Esc cancels a recording.",
     L"Отпустите клавишу — текст вставится. Esc отменяет запись."},
    {"mode_toggle_note", L"The second press inserts the text. Esc cancels a recording.",
     L"Второе нажатие вставляет текст. Esc отменяет запись."},
    {"mode_doubletap_note", L"Hold and release to insert. A double tap records until the next press. Esc cancels.",
     L"Удерживайте и отпустите — текст вставится. Двойное нажатие — запись до следующего нажатия. Esc — отмена."},
    {"space_label", L"Space between dictations", L"Пробел между диктовками"},
    {"space_note",
     L"Types a space before a dictation that continues the previous one: the same program, and since then no Enter, "
     L"Tab, Esc, arrow, Home/End/Page Up/Page Down, Ctrl/Alt/Win shortcut or click elsewhere.",
     L"Ставит пробел перед диктовкой, которая продолжает предыдущую: та же программа, и с тех пор не было Enter, Tab, "
     L"Esc, стрелок, Home/End/Page Up/Page Down, сочетаний с Ctrl/Alt/Win и щелчков мышью."},
    {"lang_label", L"Interface language:", L"Язык интерфейса:"},
    {"lang_system", L"System", L"Как в системе"},
    {"autostart_label", L"Start with Windows", L"Запускать вместе с Windows"},
    {"autostart_failed", L"Could not change the Windows startup entry.", L"Не удалось изменить автозапуск Windows."},
    {"mic_label", L"Microphone:", L"Микрофон:"},
    {"mic_default", L"System default", L"Как в системе"},
    {"mic_default_named", L"System default (%1)", L"Как в системе (%1)"},
    {"mic_unplugged", L"%1 (not connected)", L"%1 (не подключён)"},
    {"mic_unknown", L"Chosen microphone", L"Выбранный микрофон"},
    {"mic_note", L"While the chosen microphone is unplugged, the system default is used; the choice is kept.",
     L"Пока выбранный микрофон отключён, пишется микрофон по умолчанию; выбор сохраняется."},
    // Recognition
    {"model_label", L"Model:", L"Модель:"},
    {"model_v4_label", L"GigaAM-v4 — Russian and English, fast (%1 MB)", L"GigaAM-v4 — русский и английский, быстрая (%1 МБ)"},
    {"model_ml_label", L"GigaAM Multilingual-v2 — 21 languages (%1 MB)", L"GigaAM Multilingual-v2 — 21 язык (%1 МБ)"},
    {"model_missing", L"This model is not downloaded. Download it in Settings › Models.",
     L"Эта модель не скачана. Скачайте её в Настройки › Модели."},
    {"go_to_models", L"Go to Models", L"К моделям"},
    {"model_not_downloaded", L"%1 is not downloaded (Settings › Models).", L"%1 не скачана (Настройки › Модели)."},
    {"speech_lang_label", L"Speech language:", L"Язык речи:"},
    {"speech_lang_auto", L"Automatic", L"Автоматически"},
    {"speech_lang_ru_en", L"Russian + English", L"Русский + английский"},
    {"speech_lang_none", L"Only GigaAM Multilingual-v2 takes a language hint.",
     L"Подсказку языка понимает только GigaAM Multilingual-v2."},
    {"head_label", L"Output:", L"Вывод:"},
    {"head_e2e", L"e2e — punctuation and capitals", L"e2e — с пунктуацией и заглавными"},
    {"head_raw", L"raw — lowercase words, no punctuation", L"raw — строчные слова без пунктуации"},
    {"hotwords_label", L"Hotwords:", L"Подсказки слов:"},
    {"hotwords_note", L"Comma-separated words or names the recognizer should favour, e.g. Kubernetes, Grafana. "
                      L"From the next dictation.",
     L"Слова или имена через запятую, которые распознаватель будет предпочитать, например Kubernetes, Grafana. "
     L"Со следующей диктовки."},
    {"recognition_note", L"The model and the output apply after a dictation in progress. A model that is not downloaded "
                         L"is never replaced by another one.",
     L"Модель и вывод меняются после текущей диктовки. Нескачанную модель приложение никогда не подменяет другой."},
    // Models
    {"col_model", L"Model", L"Модель"},
    {"col_size", L"Size", L"Размер"},
    {"col_state", L"State", L"Состояние"},
    {"state_downloaded", L"Downloaded", L"Скачана"},
    {"state_not_downloaded", L"Not downloaded", L"Не скачана"},
    {"state_downloading", L"Downloading %1%", L"Скачивается: %1%"},
    {"state_partial", L"Partly downloaded %1% (resumes)", L"Скачана частично: %1% (докачается)"},
    {"state_failed", L"failed: %1", L"ошибка: %1"},
    {"badge_selected", L"selected", L"выбрана"},
    {"desc_v4", L"Speech recognition, Russian and English. The default: fast, with punctuation (MIT, Sber).",
     L"Распознавание речи, русский и английский. По умолчанию: быстрая, с пунктуацией (MIT, Сбер)."},
    {"desc_ml", L"Speech recognition in 21 languages, about twice the compute of GigaAM-v4 (MIT, Sber).",
     L"Распознавание речи на 21 языке, примерно вдвое больше вычислений, чем у GigaAM-v4 (MIT, Сбер)."},
    {"desc_diar", L"Speakers (who said what) in Transcribe a File: up to 8 voices, any language (NVIDIA, OpenMDW-1.1).",
     L"Спикеры (кто что сказал) в расшифровке файла: до 8 голосов, любой язык (NVIDIA, OpenMDW-1.1)."},
    {"desc_tts", L"Read Aloud: Russian speech synthesis with its two dictionaries (MIT, Sber; dictionaries CC BY-SA 4.0).",
     L"Чтение вслух: синтез русской речи и два его словаря (MIT, Сбер; словари CC BY-SA 4.0)."},
    {"btn_download", L"Download", L"Скачать"},
    {"btn_resume", L"Resume", L"Докачать"},
    {"btn_cancel", L"Cancel", L"Отмена"},
    {"btn_use", L"Use", L"Выбрать"},
    {"btn_delete", L"Delete…", L"Удалить…"},
    {"btn_open_folder", L"Open folder", L"Открыть папку"},
    {"models_dir", L"Models are kept in %1", L"Модели лежат в %1"},
    {"models_note", L"Downloads resume where they stopped and are checked (size and SHA-256) before use. "
                    L"One download at a time.",
     L"Загрузка продолжается с места остановки, файл проверяется (размер и SHA-256) до использования. "
     L"Одна загрузка за раз."},
    {"delete_title", L"Delete the model", L"Удалить модель"},
    {"delete_confirm", L"Delete %1 (%2 MB) from this computer?", L"Удалить %1 (%2 МБ) с этого компьютера?"},
    {"delete_confirm_selected", L"%1 is the dictation model: dictation stops until you download it again or pick "
                                L"another model in Settings › Recognition.",
     L"%1 — модель диктовки: диктовка перестанет работать, пока вы не скачаете её снова или не выберете другую в "
     L"Настройки › Распознавание."},
    {"delete_confirm_speakers", L"Speakers will be switched off.", L"Спикеры будут выключены."},
    {"delete_blocked_downloading", L"The model is downloading: cancel the download first.",
     L"Модель скачивается: сначала отмените загрузку."},
    {"delete_blocked_dictating", L"A dictation is recording: finish it first.", L"Идёт диктовка: сначала закончите её."},
    {"delete_blocked_busy", L"A file or a recording is being transcribed with this model: wait until it finishes.",
     L"Этой моделью сейчас расшифровывается файл или запись: дождитесь конца."},
    {"delete_blocked_speaking", L"Read Aloud is using this model: wait until it finishes.",
     L"Модель занята чтением вслух: дождитесь конца."},
    // Replacements
    {"repl_builtin", L"Built-in table: IT terms (%1 rules: «пул реквест» → pull request, «гитхаб» → GitHub)",
     L"Встроенная таблица: IT-термины (%1 правил: «пул реквест» → pull request, «гитхаб» → GitHub)"},
    {"repl_common", L"Terms that are also ordinary words (%1 rules: «питон», «кафка», «джейсон»…)",
     L"Термины, которые также обычные слова (%1 правил: «питон», «кафка», «джейсон»…)"},
    {"repl_user", L"Your rules (a rule for the same words wins over a built-in one):",
     L"Ваши правила (ваше правило для тех же слов важнее встроенного):"},
    {"col_from", L"Recognized as", L"Распознано как"},
    {"col_to", L"Write", L"Писать"},
    {"cue_from", L"recognized as", L"распознано как"},
    {"cue_to", L"write", L"писать"},
    {"btn_add", L"Add", L"Добавить"},
    {"btn_remove", L"Remove", L"Убрать"},
    {"btn_import", L"Import…", L"Импорт…"},
    {"btn_export", L"Export…", L"Экспорт…"},
    {"repl_import_title", L"Import replacement rules (TSV)", L"Импорт правил замены (TSV)"},
    {"repl_export_title", L"Export replacement rules (TSV)", L"Экспорт правил замены (TSV)"},
    {"repl_imported", L"%1 rules imported.", L"Импортировано правил: %1."},
    {"fillers_label", L"Remove fillers (at a sentence start, hesitations, a word said twice)",
     L"Убирать слова-паразиты (в начале предложения, звуки-запинки, повтор слова)"},
    {"fillers_leading", L"At the start of a sentence (one per line):", L"В начале предложения (по одному в строке):"},
    {"fillers_hesitations", L"Hesitations, anywhere (one per line):", L"Звуки-запинки, где угодно (по одному в строке):"},
    // Recordings settings
    {"keep_label", L"Keep recordings (last 100)", L"Сохранять записи (последние 100)"},
    {"keep_note", L"Each dictation's audio, the text typed and how it was recognized are kept in %1, so a wrong word "
                  L"can be checked and re-transcribed later. Nothing leaves this computer. Off by default; turning it "
                  L"off keeps the recordings already there.",
     L"Звук каждой диктовки, вставленный текст и то, как он распознан, сохраняются в %1 — чтобы потом проверить "
     L"ошибку и расшифровать заново. Ничего не уходит с компьютера. По умолчанию выключено; выключение не удаляет "
     L"уже сохранённые записи."},
    {"btn_my_recordings", L"My Recordings…", L"Мои записи…"},
    {"btn_delete_all", L"Delete All Recordings…", L"Удалить все записи…"},
    {"delete_all_confirm", L"Delete all kept recordings (audio and text)?", L"Удалить все сохранённые записи (звук и текст)?"},
    {"rec_count", L"Recordings kept: %1", L"Сохранено записей: %1"},
    // My Recordings
    {"recordings_title", L"My Recordings", L"Мои записи"},
    {"search_label", L"Search:", L"Поиск:"},
    {"recordings_count", L"%1 of %2", L"%1 из %2"},
    {"recordings_off", L"Recordings are off: new dictations are not kept. Turn them on in Settings › Recordings.",
     L"Записи выключены: новые диктовки не сохраняются. Включить: Настройки › Записи."},
    {"btn_settings", L"Settings…", L"Настройки…"},
    {"col_when", L"When", L"Когда"},
    {"col_length", L"Length", L"Длина"},
    {"col_app", L"Program", L"Программа"},
    {"col_text", L"Text", L"Текст"},
    {"btn_play", L"▶ Play", L"▶ Слушать"},
    {"btn_stop", L"■ Stop", L"■ Стоп"},
    {"btn_copy", L"Copy", L"Копировать"},
    {"retx_label", L"Re-transcribe with:", L"Расшифровать заново:"},
    {"btn_retx", L"Re-transcribe", L"Расшифровать"},
    {"retx_started", L"Re-transcribing with %1…", L"Расшифровываю заново моделью %1…"},
    {"retx_running", L"A file or recording is being transcribed…", L"Идёт расшифровка…"},
    {"retx_done", L"Re-transcribed: the text is added below.", L"Готово: новый текст добавлен ниже."},
    {"retx_failed", L"Re-transcription failed: %1", L"Расшифровать не удалось: %1"},
    {"retx_model_missing", L"%1 is not downloaded: download it in Settings › Models.",
     L"%1 не скачана: скачайте её в Настройки › Модели."},
    {"detail_typed", L"Typed:", L"Вставлено:"},
    {"detail_recognized", L"Recognized:", L"Распознано:"},
    {"detail_retx", L"Re-transcribed with %1 (%2):", L"Заново моделью %1 (%2):"},
    {"detail_separator", L"Space before it:", L"Пробел перед ней:"},
    {"delete_recording_confirm", L"Delete this recording (audio and text)?", L"Удалить эту запись (звук и текст)?"},
    {"copied", L"Copied.", L"Скопировано."},
    // Transcribe a File
    {"transcribe_title", L"Transcribe a File", L"Расшифровать файл"},
    {"transcribe_choose", L"Transcribe an audio file", L"Расшифровать аудиофайл"},
    {"btn_choose_file", L"Choose a File…", L"Выбрать файл…"},
    {"speakers_label", L"Speakers (who said what)", L"Спикеры (кто что сказал)"},
    {"spk_ready", L"Speaker model: downloaded", L"Модель спикеров: скачана"},
    {"spk_missing", L"Speaker model (%1 MB): not downloaded", L"Модель спикеров (%1 МБ): не скачана"},
    {"speakers_model_missing", L"The speaker model is not downloaded: download it here or in Settings › Models.",
     L"Модель спикеров не скачана: скачайте её здесь или в Настройки › Модели."},
    {"speakers_one_voice", L"one voice found", L"найден один голос"},
    {"speakers_failed", L"speakers failed: %1", L"спикеров определить не удалось: %1"},
    {"transcribe_hint", L"Or drop an audio file on this window: WAV, MP3, FLAC, M4A…",
     L"Или перетащите аудиофайл на это окно: WAV, MP3, FLAC, M4A…"},
    {"btn_save", L"Save As…", L"Сохранить как…"},
    {"file_decoding", L"Reading the audio…", L"Читаю звук…"},
    {"file_recognizing", L"Recognizing with %1…", L"Распознаю моделью %1…"},
    {"file_speakers", L"Telling the speakers apart…", L"Различаю голоса…"},
    {"file_done", L"%1 of audio recognized in %2", L"%1 звука распознано за %2"},
    {"file_done_speakers", L"%1 voices in %2", L"голосов: %1, за %2"},
    {"file_failed", L"Failed: %1", L"Не удалось: %1"},
    {"file_cancelled", L"Cancelled.", L"Отменено."},
    {"file_cancelling", L"Cancelling after the current step…", L"Отменяю после текущего шага…"},
    {"saved_to", L"Saved to %1", L"Сохранено: %1"},
    // First launch
    {"first_title", L"Welcome to Live Dictate", L"Добро пожаловать в Live Dictate"},
    {"first_intro", L"Dictation runs on this computer, offline. Choose the microphone and download one recognition "
                    L"model; the others are in Settings › Models.",
     L"Диктовка работает на этом компьютере, без интернета. Выберите микрофон и скачайте одну модель распознавания; "
     L"остальные — в Настройки › Модели."},
    {"first_ready", L"%1 is ready.", L"%1 готова."},
    {"first_hint", L"Then hold %1, speak and release it: the text appears where the cursor is. The key and the mode "
                   L"are in Settings › General.",
     L"Дальше: держите %1, говорите и отпустите — текст появится там, где курсор. Клавиша и режим — в "
     L"Настройки › Основные."},
    {"btn_done", L"Done", L"Готово"},
};

struct Lang {
    const char * code;
    const wchar_t * en;
    const wchar_t * ru;
};

const Lang kLanguages[] = {
    {"ru", L"Russian", L"Русский"},       {"en", L"English", L"Английский"},     {"kk", L"Kazakh", L"Казахский"},
    {"ky", L"Kyrgyz", L"Киргизский"},     {"uz", L"Uzbek", L"Узбекский"},        {"be", L"Belarusian", L"Белорусский"},
    {"fr", L"French", L"Французский"},    {"es", L"Spanish", L"Испанский"},      {"ba", L"Bashkir", L"Башкирский"},
    {"ka", L"Georgian", L"Грузинский"},   {"hy", L"Armenian", L"Армянский"},     {"ro", L"Romanian", L"Румынский"},
    {"tk", L"Turkmen", L"Туркменский"},   {"az", L"Azerbaijani", L"Азербайджанский"}, {"tg", L"Tajik", L"Таджикский"},
    {"de", L"German", L"Немецкий"},       {"it", L"Italian", L"Итальянский"},    {"nl", L"Dutch", L"Нидерландский"},
    {"pl", L"Polish", L"Польский"},       {"pt", L"Portuguese", L"Португальский"}, {"tt", L"Tatar", L"Татарский"},
};

bool g_russian = false;

std::map<std::string, std::wstring> & cache() {
    static std::map<std::string, std::wstring> c;
    return c;
}

std::set<std::wstring> placeholders(const wchar_t * s) {
    std::set<std::wstring> out;
    for (const wchar_t * p = s; *p; ++p)
        if (p[0] == L'%' && p[1] >= L'1' && p[1] <= L'9') out.insert(std::wstring(p, 2));
    return out;
}

}  // namespace

void set_ui_language(UiLanguage l) {
    if (l == UiLanguage::System) g_russian = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
    else g_russian = l == UiLanguage::Russian;
    cache().clear();
}

bool ui_russian() {
    return g_russian;
}

const std::wstring & T(const char * key) {
    auto & c = cache();
    auto it = c.find(key);
    if (it != c.end()) return it->second;
    for (const auto & e : kStrings)
        if (std::strcmp(e.key, key) == 0) return c[key] = g_russian ? e.ru : e.en;
    logf("i18n: no string for %s", key);
    return c[key] = widen(key);
}

std::wstring TF(const char * key, std::initializer_list<std::wstring> args) {
    std::wstring s = T(key), out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'%' && i + 1 < s.size() && s[i + 1] >= L'1' && s[i + 1] <= L'9') {
            const size_t n = (size_t) (s[i + 1] - L'1');
            if (n < args.size()) {
                out += *(args.begin() + n);
                ++i;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

std::wstring language_name(const std::string & code) {
    for (const auto & l : kLanguages)
        if (code == l.code) return g_russian ? l.ru : l.en;
    return widen(code);
}

bool i18n_self_check(std::string & report) {
    bool ok = true;
    std::set<std::string> seen;
    for (const auto & e : kStrings) {
        if (!seen.insert(e.key).second) {
            report += format("duplicate key %s\n", e.key);
            ok = false;
        }
        if (!*e.en || !*e.ru) {
            report += format("%s: empty translation\n", e.key);
            ok = false;
        }
        if (placeholders(e.en) != placeholders(e.ru)) {
            report += format("%s: placeholders differ\n", e.key);
            ok = false;
        }
    }
    report += format("%zu strings, %s\n", seen.size(), ok ? "ok" : "FAILED");
    return ok;
}

}  // namespace ldw
