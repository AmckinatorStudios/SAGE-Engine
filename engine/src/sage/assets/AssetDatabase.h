#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// ---------------------------------------------------------------------------
// База ассетов: устойчивая личность файла.
//
// ЗАЧЕМ. До этого ассет опознавался ПУТЁМ. Путь — не личность, а адрес: он
// меняется от переименования, от переноса в другую папку, от наведения порядка
// в проекте. Каждое такое движение молча ломало сцены — молча в буквальном
// смысле: сцена загружалась, объект оставался на месте, просто без модели и
// без материала, а в логе не было ни строчки. Найти причину можно было только
// вспомнив, что вчера переименовал файл.
//
// Здесь у каждого ассета появляется GUID — 128-битный номер, который выдаётся
// один раз и живёт рядом с файлом в сайдкаре `<имя>.meta`. Сцена ссылается на
// GUID; путь тоже сохраняется, но как ПОДСКАЗКА для человека, а не как
// личность. Переименовали файл — .meta переехал вместе с ним, GUID тот же,
// ссылка цела.
//
// ПОЧЕМУ САЙДКАР, А НЕ ОДИН ОБЩИЙ ФАЙЛ-РЕЕСТР. Реестр — это отдельный файл,
// который надо держать в согласии с содержимым папок, и рассогласовать его
// проще всего именно тем действием, ради которого всё затевалось: файл
// переименовали мимо редактора (в проводнике, в git, скриптом). Сайдкар
// переезжает вместе с файлом сам, и любой инструмент, который переносит файлы,
// переносит и его — потому что он лежит рядом и называется так же.
//
// ЧЕГО ЗДЕСЬ НЕТ. Это не система импорта: база не превращает .png в текстуру и
// не печёт бандлы. Она отвечает ровно на два вопроса — «какой файл скрывается
// за этим GUID» и «кто на него ссылается», — и оба нужны прямо сейчас, а
// импорт и бандлы решают другие задачи и должны появляться отдельно.
// ---------------------------------------------------------------------------
namespace sage {

// Личность ассета: 128 бит. Строкой в файлах хранится как 32 шестнадцатеричных
// символа — так его видно глазами в diff'е и можно скопировать.
struct AssetGuid {
    uint64_t High = 0;
    uint64_t Low = 0;

    bool Valid() const { return High != 0 || Low != 0; }
    bool operator==(const AssetGuid& o) const { return High == o.High && Low == o.Low; }
    bool operator!=(const AssetGuid& o) const { return !(*this == o); }

    std::string ToString() const;
    // Пустой/битый текст даёт невалидный GUID, а не исключение: ссылка на
    // несуществующий ассет — обычное состояние проекта в работе, и падать на
    // ней нельзя.
    static AssetGuid FromString(const std::string& text);
    // Новый случайный GUID.
    static AssetGuid Generate();
};

struct AssetGuidHash {
    size_t operator()(const AssetGuid& g) const {
        // Смешиваем половины: младшая часть у последовательно сгенерированных
        // GUID может отличаться слабо, и брать её одну значило бы сложить всё
        // в одну корзину.
        return (size_t)(g.High ^ (g.Low * 0x9E3779B97F4A7C15ull));
    }
};

// Одна запись базы.
struct AssetRecord {
    AssetGuid Guid;
    std::string Path;      // путь ОТНОСИТЕЛЬНО корня проекта, через '/'
    std::string Type;      // "model", "material", "texture", "script", "scene", ...
};

class AssetDatabase {
public:
    AssetDatabase() = default;

    AssetDatabase(const AssetDatabase&) = delete;
    AssetDatabase& operator=(const AssetDatabase&) = delete;

    // База одна на проект: она отвечает на вопросы из сцены, из загрузчиков и
    // из редактора, и две разных базы означали бы разные ответы на один
    // вопрос. Владеет ею sage::EngineContext — Instance() лишь ведёт туда и
    // своего состояния не имеет. Новому коду базу ПЕРЕДАЮТ ссылкой.
    static AssetDatabase& Instance();

    // Сканирует каталог проекта, заводя GUID для файлов, у которых его нет.
    // Возвращает число найденных ассетов. Повторный вызов ДОПОЛНЯЕТ базу и
    // обновляет пути: именно так база узнаёт о переименованиях.
    int ScanProject(const std::string& projectDir);
    void ForgetMissingProjectFiles();

    // Путь по GUID (пусто — такого нет). Это и есть починка переименований:
    // сцена спрашивает по GUID и получает АКТУАЛЬНЫЙ путь.
    std::string PathOf(const AssetGuid& guid) const;
    // GUID по пути (невалидный — файл не в базе).
    AssetGuid GuidOf(const std::string& path) const;

    // Зарегистрировать файл вручную (создание ассета из редактора). Если у него
    // уже есть .meta, вернётся GUID оттуда — повторная регистрация не должна
    // менять личность.
    AssetGuid Register(const std::string& path, const std::string& type = "");

    // ОГЛАВЛЕНИЕ БАЗЫ ДЛЯ СОБРАННОЙ ИГРЫ. Сайдкары .meta в пакет не едут (это
    // данные редактора), а без них игра не знает, какой GUID какой путь: база
    // собиралась сканированием ДИСКА рядом с exe, находила там пять файлов и
    // объявляла битой каждую ссылку сцены — вдобавок раскладывая .meta по
    // папке игры. Сборка кладёт в пакет индекс (ExportIndex), плеер читает его
    // (LoadIndex) вместо сканирования.
    std::string ExportIndex() const;
    int LoadIndex(const std::string& json);
    static constexpr const char* kIndexFile = "assetdb.json";

    const std::vector<AssetRecord>& All() const { return m_records; }
    int Count() const { return (int)m_records.size(); }
    const std::string& ProjectDir() const { return m_projectDir; }

    // --- Зависимости --------------------------------------------------------
    //
    // Кто на кого ссылается. Нужно затем, что «удалить ассет» и «переименовать
    // ассет» — операции, у которых есть последствия, и показать их надо ДО, а
    // не после.
    void ClearDependencies();
    void AddDependency(const AssetGuid& from, const AssetGuid& to);
    // Кто ссылается на этот ассет.
    std::vector<AssetGuid> Dependents(const AssetGuid& guid) const;
    // На кого ссылается этот ассет.
    std::vector<AssetGuid> Dependencies(const AssetGuid& guid) const;

    // Ссылки, которые никуда не ведут: GUID есть, файла нет. Это ровно то, что
    // раньше происходило молча.
    struct BrokenRef {
        AssetGuid From;      // кто ссылается (может быть невалидным — сцена)
        AssetGuid Missing;   // на что
        std::string Hint;    // последний известный путь — чтобы было что искать
    };
    const std::vector<BrokenRef>& Broken() const { return m_broken; }
    void NoteBroken(const AssetGuid& from, const AssetGuid& missing, const std::string& hint);
    void ClearBroken() { m_broken.clear(); }

    // --- Разрешение ссылки --------------------------------------------------
    //
    // Главная функция базы для загрузчиков. Правила разрешения расставлены по
    // убыванию доверия, и порядок здесь — суть всего механизма:
    //
    //   1. GUID найден — берём его путь. Файл могли переименовать, и это
    //      единственный способ узнать новое имя.
    //   2. GUID не найден, но путь существует — берём путь и ЗАВОДИМ GUID.
    //      Так открываются проекты, сделанные до появления базы.
    //   3. Ничего не найдено — пусто и запись в список сломанных. Молчать
    //      нельзя: молчание и было исходной болезнью.
    std::string Resolve(const AssetGuid& guid, const std::string& pathHint,
                        const AssetGuid& referencedBy = {});

    // Путь, по которому файл РЕАЛЬНО открывается из текущего каталога процесса.
    //
    // Пути в проекте пишутся относительно его корня ("assets/materials/x"), и
    // это верно ровно до тех пор, пока процесс запущен ИЗ корня проекта. Так
    // работает собранная игра — и так НЕ работает редактор, который живёт в
    // своём каталоге и открывает чужие проекты. Разница выглядела безобидно
    // («в игре всё на месте»), а стоила того, что в редакторе вода теряла свой
    // материал и рисовалась серой: ошибка была в логе, но правку сцены никто
    // не прерывал, и в глаза это не бросалось.
    //
    // Относительные пути всегда разрешаются от корня проекта, в том числе
    // для отсутствующих файлов. Выход через .. запрещён (пустой результат).
    // Абсолютные пути и пути без активного проекта остаются как даны.
    std::string LocatePath(const std::string& path) const;

    // Сбросить всё (смена проекта). База привязана к каталогу проекта, и
    // тащить в новый проект записи старого нельзя.
    void Clear();
    // Owner-thread transaction: exchange project records while keeping service
    // object addresses stable. Stop resource streaming before calling.
    void SwapProjectState(AssetDatabase& other) noexcept;

    // Читает/пишет сайдкар. Публичные, потому что нужны инструментам импорта.
    static AssetGuid ReadMeta(const std::string& assetPath, std::string* outType = nullptr);
    static bool WriteMeta(const std::string& assetPath, const AssetGuid& guid,
                          const std::string& type);
    // Тип по расширению файла — единая таблица для базы и редактора.
    static std::string TypeFromExtension(const std::string& path);

private:
    std::string m_projectDir;
    std::vector<AssetRecord> m_records;
    std::unordered_map<AssetGuid, size_t, AssetGuidHash> m_byGuid;
    std::unordered_map<std::string, size_t> m_byPath;

    std::unordered_map<AssetGuid, std::vector<AssetGuid>, AssetGuidHash> m_dependsOn;
    std::unordered_map<AssetGuid, std::vector<AssetGuid>, AssetGuidHash> m_dependedBy;
    std::vector<BrokenRef> m_broken;
};

} // namespace sage
