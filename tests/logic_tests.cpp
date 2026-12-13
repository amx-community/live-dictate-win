// Unit tests of the pure logic: replacements and fillers (cleanup.cpp), words -> speakers (speakers.cpp).
// Ported from the Live Dictate for macOS test suites (TextCleanupTests, SpeakerTests, ReplacementsTests;
// https://github.com/amx-community/live-dictate, MIT).
//
// Usage: logic_tests.exe <dir with replacements-ru.tsv and replacements-ru-common-words.tsv>  (the repo's res\)
// Exit code 0 when every check passes.
#include "../src/cleanup.h"
#include "../src/speakers.h"

#include <windows.h>

#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace ldw;

namespace {

int g_checks = 0, g_failed = 0;
const char * g_test = "";

void print_utf8(const std::string & s) {
    // The console may not be UTF-8: write wide text to it.
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(h, &mode)) {
        DWORD written;
        WriteConsoleW(h, w.data(), (DWORD) w.size(), &written, nullptr);
    } else {
        fwrite(s.data(), 1, s.size(), stdout);
    }
}

void check(bool ok, const std::string & what, int line) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    print_utf8(std::string("FAIL ") + g_test + " (line " + std::to_string(line) + "): " + what + "\n");
}

void check_eq(const std::string & got, const std::string & want, int line) {
    check(got == want, "got \"" + got + "\", want \"" + want + "\"", line);
}

#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)
#define CHECK_EQ(a, b) check_eq((a), (b), __LINE__)
#define TEST(name) g_test = name

ReplacementRule R(const char * from, const char * to, bool enabled = true) {
    return make_rule(from, to, enabled);
}

std::wstring wide(const std::string & s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::wstring key(const std::string & s) {
    std::wstring w = wide(s);
    CharLowerBuffW(w.data(), (DWORD) w.size());
    for (auto & c : w)
        if (c == L'ё') c = L'е';
    return w;
}

// ---------------------------------------------------------------------------------------------------------------
// TextCleanupTests

Replacements rules() {
    return Replacements({R("пул реквест", "pull request"), R("пул реквесты", "pull requests"), R("джейсон", "JSON"),
                         R("джейсона", "JSON"), R("гитхаб", "GitHub"), R("гитхабе", "GitHub'е"), R("апи", "API"),
                         R("мейнлайн", "mainline"), R("мёрж реквест", "merge request"), R("postgress", "Postgres"),
                         R("postgres ql", "PostgreSQL")});
}

void text_cleanup_tests() {
    const Replacements r = rules();
    TEST("wholeWordsAreReplacedCaseInsensitively");
    CHECK_EQ(r.apply("открой пул реквест на гитхабе"), "открой pull request на GitHub'е");
    CHECK_EQ(r.apply("Положи в ДЖЕЙСОН и отдай через апи."), "Положи в JSON и отдай через API.");
    CHECK_EQ(r.apply("формат джейсона сломан"), "формат JSON сломан");
    CHECK_EQ(r.apply("смотри пул реквесты"), "смотри pull requests");

    TEST("neverInsideAnotherWord");
    CHECK_EQ(r.apply("записи и запись, апишка"), "записи и запись, апишка");
    CHECK_EQ(r.apply("капитан"), "капитан");
    CHECK_EQ(r.apply("гитхабовский"), "гитхабовский");

    TEST("punctuationAroundIsKeptAndTheFirstCapitalFollowsALowercaseTarget");
    CHECK_EQ(r.apply("Пул реквест, джейсон; (апи)!"), "Pull request, JSON; (API)!");
    CHECK_EQ(r.apply("«Мейнлайн» обновили."), "«Mainline» обновили.");
    CHECK_EQ(r.apply("Гитхаб упал"), "GitHub упал");
    CHECK_EQ(r.apply("Апи, апи"), "API, API");

    TEST("severalWordsWinOverOneAndMatchAcrossAHyphenOrSpaces");
    CHECK_EQ(r.apply("пул-реквест"), "pull request");
    CHECK_EQ(r.apply("пул  реквест"), "pull request");
    CHECK_EQ(r.apply("пул, реквест"), "пул, реквест");
    CHECK_EQ(r.apply("мерж реквест в Postgres QL и postgress"), "merge request в PostgreSQL и Postgres");
    CHECK_EQ(r.apply("пул соединений"), "пул соединений");

    TEST("userRulesOverrideTheBuiltIns");
    {
        const Replacements u({R("апи", "API"), R("гитхаб", "GitHub")},
                             {R("апи", "api"), R("гитхаб", "GitHub", false), R("кубер", "Kubernetes")});
        CHECK_EQ(u.apply("апи на гитхаб в кубер"), "api на гитхаб в Kubernetes");
        CHECK(u.count() == 2);
        CHECK_EQ(Replacements().apply("апи"), "апи");
    }

    TEST("rulesCarryNoControlCharacters");
    {
        const ReplacementRule c = R(" ку‮" "бер\t", "Kuber\tnetes\a‏");
        CHECK_EQ(c.from, "кубер");
        CHECK_EQ(c.to, "Kuber netes");
        CHECK(!rule_valid(R("‮\t", "x")));
        const auto back = parse_rules_tsv(rules_tsv({c}));
        CHECK(back.size() == 1 && back[0] == c);
    }

    TEST("rulesGoThroughTSV");
    {
        const std::vector<ReplacementRule> list = {R("апи", "API"), R("пул реквест", "pull request", false)};
        const std::string text = rules_tsv(list);
        CHECK_EQ(text, "апи\tAPI\nпул реквест\tpull request\toff\n");
        CHECK(parse_rules_tsv("# comment\n" + text + "no tab here\n\t\n") == list);
        // A BOM and Windows line ends, as Notepad saves a file.
        CHECK(parse_rules_tsv("\xEF\xBB\xBF" "апи\tAPI\r\nпул реквест\tpull request\toff\r\n") == list);
    }

    const FillerRemoval f;
    TEST("fillersGoOnlyAtTheStartOfASentence");
    CHECK_EQ(f.apply("Ну, короче, я думаю, что это работает."), "Я думаю, что это работает.");
    CHECK_EQ(f.apply("Вот смотри. Ну вот я и говорю."), "Смотри. Я и говорю.");
    CHECK_EQ(f.apply("Это вот как раз то, что как бы нужно."), "Это вот как раз то, что как бы нужно.");
    CHECK_EQ(f.apply("Как бы то ни было, поехали."), "Как бы то ни было, поехали.");
    CHECK_EQ(f.apply("Ну да, конечно."), "Ну да, конечно.");
    CHECK_EQ(f.apply("Как бы это сказать."), "Как бы это сказать.");
    CHECK_EQ(f.apply("Как бы мне успеть?"), "Как бы мне успеть?");
    {
        FillerRemoval kb;
        kb.leading = {"как бы"};
        CHECK_EQ(kb.apply("Как бы мне успеть?"), "Мне успеть?");
    }
    CHECK_EQ(f.apply("Ну."), "Ну.");

    TEST("hesitationsGoAnywhere");
    CHECK_EQ(f.apply("Я, э, думаю, что ээ это так."), "Я думаю, что это так.");
    CHECK_EQ(f.apply("Э, привет."), "Привет.");
    CHECK_EQ(f.apply("Готово, ээ."), "Готово.");
    CHECK_EQ(f.apply("Это м-м сложно."), "Это сложно.");
    CHECK_EQ(f.apply("So, um, I think uh it works."), "I think it works.");
    CHECK_EQ(f.apply("Ээ."), "");
    CHECK_EQ(f.apply("5 мм, а не 3."), "5 мм, а не 3.");
    CHECK_EQ(f.apply("Открой эм ди файл."), "Открой эм ди файл.");
    CHECK_EQ(f.apply("Э-э, начнём."), "Начнём.");
    CHECK_EQ(f.apply("Эмоции и эмодзи"), "Эмоции и эмодзи");

    TEST("aFillerJoinedByAHyphenIsAWordOfItsOwn");
    CHECK_EQ(f.apply("Ну-ка, покажи."), "Ну-ка, покажи.");
    CHECK_EQ(f.apply("Вот-вот начнётся."), "Вот-вот начнётся.");
    {
        FillerRemoval well;
        well.leading = {"well"};
        CHECK_EQ(well.apply("Well-known fact."), "Well-known fact.");
    }
    CHECK_EQ(f.apply("Типа-того сказал."), "Типа-того сказал.");
    CHECK_EQ(f.apply("Well done."), "Well done.");
    CHECK_EQ(f.apply("Like I said, it works."), "Like I said, it works.");
    CHECK_EQ(f.apply("Типа того, да."), "Типа того, да.");
    CHECK_EQ(f.apply("Ну, ну, хватит."), "Ну, ну, хватит.");
    CHECK_EQ(f.apply("Значит так. Начнём."), "Значит так. Начнём.");
    CHECK_EQ(f.apply("Э-э-э, привет."), "Привет.");
    {
        FillerRemoval h;
        h.leading = {};
        h.hesitations = {"э", "э-э"};
        CHECK_EQ(h.apply("Э-э-э, привет."), "Э-э-э, привет.");
    }

    TEST("immediateRepeatsKeepOneCopy");
    CHECK_EQ(f.apply("я я думаю"), "я думаю");
    CHECK_EQ(f.apply("Мы, мы пошли туда туда."), "Мы пошли туда.");
    CHECK_EQ(f.apply("да да, очень очень"), "да да, очень очень");
    CHECK_EQ(f.apply("один один ноль два"), "один один ноль два");
    CHECK_EQ(f.apply("Код 7 7 3."), "Код 7 7 3.");
    CHECK_EQ(f.apply("чуть чуть, еле еле, много много, тихо тихо, давно давно"),
             "чуть чуть, еле еле, много много, тихо тихо, давно давно");
    CHECK_EQ(f.apply("I think that that is fine, he had had it."), "I think that that is fine, he had had it.");
    CHECK_EQ(f.apply("Пошли. Пошли!"), "Пошли. Пошли!");

    TEST("cleanupIsReplacementsThenFillers");
    {
        TextCleanup c;
        c.replacements = rules();
        c.fillers_on = true;
        CHECK_EQ(c.apply("Ну, я я про апи"), "Я про API");
        const TextCleanup none;
        CHECK_EQ(none.apply("Ну, апи"), "Ну, апи");
        CHECK(none.identity() && !c.identity());
    }

    TEST("surrogatesAndMarksSurvive");
    {
        // An emoji (a surrogate pair) is not a word and passes through; a combining accent stays with its word.
        CHECK_EQ(r.apply("апи \xF0\x9F\x98\x80 апи"), "API \xF0\x9F\x98\x80 API");
        CHECK_EQ(r.apply("апи\xCC\x81"), "апи\xCC\x81");
        CHECK_EQ(f.apply("я я \xF0\x9F\x98\x80"), "я \xF0\x9F\x98\x80");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// ReplacementsTableTests (the shipped tables)

const char * kOrdinary[] = {
    "Купил редис на рынке.", "Джейсон Стэтхэм снялся в новом фильме.", "Я видел Джейсона вчера.",
    "Подарок от Джейсоне не пришёл.", "С Джейсоном мы друзья.", "Все Джейсоны пришли.", "Нет у нас Джейсонов.",
    "Питон проглотил кролика.", "Кафка написал «Процесс».", "Остров Котлин в заливе.",
    "Гемма — красивое имя.", "У Геммы день рождения.", "Позвони Гемме.", "Встретил Гемму.",
    "Свифт написал Гулливера.", "Докер разгружал судно.", "Сын докера.", "О докере.", "Стал докером.",
    "Сайдкик главного героя.", "My sidekick is late.", "The copilot landed the plane.",
    "A tailwind helped us.", "Call the local host of the party.", "Cisco IOS update.", "Rast an der Raststätte.",
    "Víctor Jara sang.",
};

void table_tests(const std::wstring & dir) {
    const auto a = load_rules_file(dir + L"\\replacements-ru.tsv");
    const auto b = load_rules_file(dir + L"\\replacements-ru-common-words.tsv");

    TEST("theTableParsesWholeAndHasNoDuplicates");
    CHECK(a.size() == 178);
    CHECK(b.size() == 27);
    {
        std::set<std::wstring> keys;
        bool all_ok = true;
        for (const auto & r : a) {
            keys.insert(key(r.from));
            all_ok = all_ok && r.enabled && !r.to.empty() && r.from != r.to;
        }
        CHECK(keys.size() == a.size());
        CHECK(all_ok);
        for (const auto & r : b) keys.insert(key(r.from));
        CHECK(keys.size() == a.size() + b.size());  // no term is in both groups
    }

    TEST("theTableFixesTypicalRecognitions");
    {
        const Replacements r(a);
        CHECK_EQ(r.apply("Открыл пул реквест на гитхабе, поправил ямл через апи."),
                 "Открыл pull request на GitHub'е, поправил YAML через API.");
        CHECK_EQ(r.apply("Логи в кибане, а модель — виспер и гигаэм."), "Логи в Kibana, а модель — Whisper и GigaAM.");
        CHECK_EQ(r.apply("Подняли postgress и Rabbit MQ на Mac OS."), "Подняли Postgres и RabbitMQ на macOS.");
        const std::string russian =
            "Закоммитил и запушил деплой, записи на фронтенде, руби дрова, пул соединений, Клод пришёл.";
        CHECK_EQ(r.apply(russian), russian);
    }

    TEST("ordinaryWordsStayUnlessTheirGroupIsOn");
    {
        for (const auto & r : b) {
            bool found = false;
            for (const char * s : kOrdinary) found = found || key(s).find(key(r.from)) != std::wstring::npos;
            CHECK(found);
        }
        const TextCleanup defaults = CleanupSettings().make({}, a, b);
        for (const char * s : kOrdinary) CHECK_EQ(defaults.apply(s), s);
        CleanupSettings on;
        on.builtin_common = true;
        CHECK_EQ(on.make({}, a, b).apply("Пишу на питоне? Нет, на питон."), "Пишу на питоне? Нет, на Python.");
        CHECK_EQ(defaults.apply("Открой джейсон файл и докер контейнер."), "Открой JSON-файл и Docker-контейнер.");
    }

    TEST("userRulesRoundTripThroughTheirFile");
    {
        const std::vector<ReplacementRule> user = {R("кубер", "Kubernetes"), R("апи", "api", false)};
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const std::wstring path = std::wstring(tmp) + L"ldw-rules-test.tsv";
        FILE * fp = nullptr;
        _wfopen_s(&fp, path.c_str(), L"wb");
        CHECK(fp != nullptr);
        if (!fp) return;
        const std::string text = rules_tsv(user);
        fwrite(text.data(), 1, text.size(), fp);
        fclose(fp);
        CHECK(load_rules_file(path) == user);
        DeleteFileW(path.c_str());
        CHECK(load_rules_file(path).empty());
        CleanupSettings s;
        CHECK_EQ(s.make(user, {R("апи", "API")}, {}).apply("апи в кубер"), "апи в Kubernetes");
        s.builtin = false;
        s.fillers = true;
        CHECK_EQ(s.make({}, {R("апи", "API")}, {}).apply("Ну, апи"), "Апи");
        // The command line: the unambiguous group only, nothing of the app's settings.
        TextCleanup cli;
        cli.replacements = Replacements(a);
        CHECK_EQ(cli.apply("Ну, апи на питоне"), "Ну, API на питоне");
    }

    TEST("replicasAreCleanedAndEmptyOnesGo");
    {
        TextCleanup c;
        c.replacements = Replacements({R("апи", "API")});
        c.fillers_on = true;
        SpeakerTranscript t;
        t.speakers = {"A", "B"};
        t.replicas = {Replica{"A", "speaker_0", 0, 1, "ээ"}, Replica{"B", "speaker_1", 1, 2, "апи готов"}};
        const SpeakerTranscript out = cleaned(t, c);
        CHECK(out.replicas.size() == 1 && out.replicas[0].text == "API готов");
        CHECK(cleaned(t, TextCleanup()).replicas == t.replicas);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// SpeakerAttributionTests

SpeakerTurn T(const char * voice, double start, double end) {
    return SpeakerTurn{start, end, voice, 1};
}

TimedWord W(double start, double end, const char * text) {
    return TimedWord{start, end, text};
}

using Opt = std::optional<std::string>;

std::vector<Opt> voices(const std::vector<TimedWord> & w, const std::vector<SpeakerTurn> & t) {
    return speaker_voices(w, t);
}

std::vector<Opt> V(std::initializer_list<const char *> l) {
    std::vector<Opt> out;
    for (const char * s : l) out.push_back(std::string(s));
    return out;
}

std::vector<std::string> lines(const std::vector<TimedWord> & w, const std::vector<SpeakerTurn> & t) {
    std::vector<std::string> out;
    for (const auto & r : attribute_speakers(w, t).replicas) out.push_back(r.speaker + ": " + r.text);
    return out;
}

void speaker_tests() {
    TEST("wordGoesToTheVoiceOverlappingItLongest");
    {
        const std::vector<SpeakerTurn> turns = {T("s0", 0, 1.2), T("s1", 1.2, 3)};
        CHECK(voices({W(1.0, 1.6, "да")}, turns) == V({"s1"}));
        CHECK(voices({W(0.9, 1.3, "да")}, turns) == V({"s0"}));
    }

    TEST("overlapIsSummedOverAVoicesTurns");
    CHECK(voices({W(0, 0.55, "слово")}, {T("s0", 0, 0.15), T("s1", 0.15, 0.4), T("s0", 0.4, 0.55)}) == V({"s0"}));

    TEST("overlappingSpeechTieGoesToTheVoiceThatAppearedFirst");
    CHECK(voices({W(2.2, 2.8, "вместе")}, {T("speaker_1", 0, 5), T("speaker_0", 2, 3)}) == V({"speaker_1"}));

    TEST("zeroLengthWordCountsAsAPoint");
    {
        const std::vector<SpeakerTurn> turns = {T("a", 0.5, 1.5), T("b", 1.5, 2)};
        CHECK(voices({W(1.0, 1.0, "и")}, turns) == V({"a"}));
        CHECK(voices({W(1.5, 1.5, "и")}, turns) == V({"b"}));
    }

    TEST("pauseInsideASentenceKeepsThePreviousVoice");
    CHECK(voices({W(0.5, 0.8, "я"), W(1.3, 1.6, "думаю"), W(2.1, 2.5, "Нет.")}, {T("a", 0, 1), T("b", 2, 3)}) ==
          V({"a", "a", "b"}));

    TEST("pauseAfterASentenceGoesToTheTurnThatFollows");
    CHECK(voices({W(0.3, 0.9, "Привет."), W(1.3, 1.5, "Ну"), W(2.1, 2.5, "здравствуй.")}, {T("a", 0, 1), T("b", 2, 3)}) ==
          V({"a", "b", "b"}));

    TEST("longPauseIsNotBridgedEvenInsideASentence");
    CHECK(voices({W(0.5, 0.8, "раз"), W(4.0, 4.2, "два")}, {T("a", 0, 1), T("b", 4.6, 6)}) == V({"a", "b"}));

    TEST("wordFarFromEveryTurnGoesToTheNearestOne");
    {
        const std::vector<TimedWord> words = {W(0.1, 0.5, "Всё."), W(10, 10.5, "Эхо.")};
        CHECK(voices(words, {T("a", 0, 1), T("b", 12, 13)}) == V({"a", "b"}));
        CHECK(voices(words, {T("a", 0, 9.8), T("b", 12, 13)}) == V({"a", "a"}));
    }

    TEST("newSpeakersFirstWordsAtTheEndOfTheOldSentenceMoveToThem");
    CHECK(lines({W(0.2, 0.8, "Хорошо."), W(1, 2, "Спасибо."), W(2.5, 2.7, "А"), W(2.75, 2.9, "я"), W(3.2, 3.6, "думаю"),
                 W(3.7, 4.2, "иначе.")},
                {T("a", 0, 3), T("b", 3, 6)}) == std::vector<std::string>{"A: Хорошо. Спасибо.", "B: А я думаю иначе."});

    TEST("aLongerTailOrNoSentenceEndStaysWithTheOldSpeaker");
    {
        const std::vector<SpeakerTurn> turns = {T("a", 0, 3), T("b", 3, 6)};
        CHECK(lines({W(0.2, 0.8, "Хорошо."), W(2.2, 2.4, "А"), W(2.5, 2.7, "вот"), W(2.75, 2.9, "я"), W(3.2, 3.6, "думаю.")},
                    turns) == std::vector<std::string>{"A: Хорошо. А вот я", "B: думаю."});
        CHECK(lines({W(0.2, 0.8, "хорошо"), W(1, 2, "спасибо"), W(2.5, 2.7, "а"), W(3.2, 3.6, "думаю")}, turns) ==
              std::vector<std::string>{"A: хорошо спасибо а", "B: думаю"});
        CHECK(lines({W(0.2, 0.8, "Хорошо."), W(1.0, 1.4, "А"), W(2.3, 2.5, "я"), W(3.2, 3.6, "думаю.")}, turns) ==
              std::vector<std::string>{"A: Хорошо. А я", "B: думаю."});
    }

    TEST("shortInterjectionDoesNotSplitAReplica");
    {
        std::vector<TimedWord> words = {W(0.2, 0.5, "Я"),   W(0.6, 1.0, "хотел"), W(1.1, 2.9, "сказать,"),
                                        W(3.0, 3.2, "угу"), W(3.3, 3.6, "что"),   W(3.7, 4.0, "это"),
                                        W(4.1, 4.6, "важно.")};
        CHECK(lines(words, {T("a", 0, 3), T("b", 3.0, 3.25), T("a", 3.25, 6)}) ==
              std::vector<std::string>{"A: Я хотел сказать, угу что это важно."});
        words[3] = W(3.0, 3.4, "угу");
        words[4] = W(3.45, 3.6, "что");
        CHECK(lines(words, {T("a", 0, 3), T("b", 3.0, 3.42), T("a", 3.42, 6)}) ==
              std::vector<std::string>{"A: Я хотел сказать,", "B: угу", "A: что это важно."});
    }

    TEST("shortRunBetweenTwoDifferentSpeakersOrAtTheEndStays");
    {
        const std::vector<TimedWord> words = {W(0.5, 1.9, "раз"), W(2.0, 2.15, "два"), W(2.5, 3.5, "три")};
        CHECK(lines(words, {T("a", 0, 2), T("b", 2, 2.2), T("c", 2.2, 4)}) ==
              std::vector<std::string>{"A: раз", "B: два", "C: три"});
        CHECK(lines({words[0], words[1]}, {T("a", 0, 2), T("b", 2, 2.2)}) == std::vector<std::string>{"A: раз", "B: два"});
    }

    TEST("consecutiveTurnsOfOneSpeakerAreOneReplica");
    {
        const auto t = attribute_speakers(
            {W(0.2, 1.0, "Первая"), W(1.1, 1.9, "часть,"), W(2.6, 3.4, "вторая."), W(4.1, 4.8, "Ответ.")},
            {T("a", 0, 2), T("a", 2.5, 4), T("b", 4, 5)});
        CHECK(t.replicas.size() == 2);
        if (t.replicas.size() == 2) {
            CHECK_EQ(t.replicas[0].text, "Первая часть, вторая.");
            CHECK_EQ(t.replicas[1].text, "Ответ.");
            CHECK(t.replicas[0].start == 0.2 && t.replicas[0].end == 3.4);
            CHECK(t.replicas[1].start == 4.1 && t.replicas[1].end == 4.8);
        }
    }

    TEST("speakersAreLabelledInOrderOfTheirFirstWord");
    {
        const auto t = attribute_speakers({W(1.1, 1.8, "Раз."), W(2.1, 2.8, "Два."), W(3.1, 3.8, "Три.")},
                                          {T("speaker_0", 0, 1), T("speaker_1", 1, 2), T("speaker_0", 2, 3),
                                           T("speaker_2", 3, 4)});
        CHECK(t.speakers == std::vector<std::string>({"A", "B", "C"}));
        std::vector<std::string> v;
        for (const auto & r : t.replicas) v.push_back(r.voice);
        CHECK(v == std::vector<std::string>({"speaker_1", "speaker_0", "speaker_2"}));
        CHECK_EQ(t.text(), "[00:01] A: Раз.\n[00:02] B: Два.\n[00:03] C: Три.");
    }

    TEST("withoutTurnsTheTextIsOneReplicaWithoutASpeaker");
    {
        const auto t = attribute_speakers({W(0, 0.5, "Один"), W(0.6, 1, " голос. ")}, {});
        CHECK(t.speakers.empty());
        CHECK(t.replicas == std::vector<Replica>{Replica{"", "", 0, 1, "Один голос."}});
        CHECK_EQ(t.text(), "[00:00] Один голос.");
        CHECK(attribute_speakers({}, {T("a", 0, 1)}).replicas.empty());
        const auto blank = attribute_speakers({W(0, 0.2, " "), W(0.3, 0.6, "Да.")}, {T("a", 0, 0), T("b", 0, 1)});
        CHECK(blank.replicas.size() == 1 && blank.replicas[0].speaker == "A");
    }

    TEST("clockAndNames");
    CHECK_EQ(SpeakerTranscript::clock(0), "00:00");
    CHECK_EQ(SpeakerTranscript::clock(61.9), "01:01");
    CHECK_EQ(SpeakerTranscript::clock(3599.99), "59:59");
    CHECK_EQ(SpeakerTranscript::clock(3725), "1:02:05");
    CHECK_EQ(SpeakerTranscript::clock(-1), "00:00");
    CHECK_EQ(speaker_name(25), "Z");
    CHECK_EQ(speaker_name(26), "AA");
    CHECK_EQ(speaker_name(27), "AB");
    CHECK_EQ(speaker_name(0), "A");

    TEST("sentenceEnds");
    for (const char * w : {"Да.", "как?", "Ура!", "ну…", " конец. "}) check(ends_sentence(w), w, __LINE__);
    for (const char * w : {"да,", "и", "т.е", "«цитата»"}) check(!ends_sentence(w), w, __LINE__);

    TEST("anHourOfWordsIsAttributed");
    {
        std::vector<SpeakerTurn> turns;
        double t = 0;
        for (int i = 0; i < 2000; ++i) {
            const double len = 1.0 + (double) (i % 7);
            turns.push_back(SpeakerTurn{t, t + len, "speaker_" + std::to_string(i % 3), 1});
            t += len + 0.2;
        }
        std::vector<TimedWord> words;
        double w = 0;
        while (w < t) {
            words.push_back(TimedWord{w, w + 0.25, words.size() % 9 == 8 ? "конец." : "слово"});
            w += 0.4;
        }
        const double t0 = GetTickCount64() / 1000.0;
        const auto r = attribute_speakers(words, turns);
        const double dt = GetTickCount64() / 1000.0 - t0;
        CHECK(r.speakers == std::vector<std::string>({"A", "B", "C"}));
        CHECK(r.replicas.size() > 1000 && r.replicas.size() < 2500);
        CHECK(dt < 5);
        printf("  an hour: %zu words, %zu turns -> %zu replicas in %.2f s\n", words.size(), turns.size(),
               r.replicas.size(), dt);
    }
}

}  // namespace

int wmain(int argc, wchar_t ** argv) {
    const std::wstring dir = argc > 1 ? argv[1] : L"res";
    text_cleanup_tests();
    table_tests(dir);
    speaker_tests();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
