#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Пакет игры (.sagepak) и виртуальная файловая система поверх него.
//
// ЗАЧЕМ. Сборка игры до сих пор копировала папку проекта КАК ЕСТЬ: исходные
// .lua, .sage, картинки, всё россыпью рядом с exe. Три следствия, и ни одно не
// косметическое:
//
//   • старт медленный. Открыть тысячу мелких файлов дороже, чем прочитать один
//     большой, и на HDD или сетевом диске разница не в проценты;
//   • игра открывается блокнотом. Любой человек правит логику уровня в .lua и
//     переписывает баланс в .sage — не «взлом», а обычное любопытство, но автор
//     об этом не просил;
//   • размер. Текстовые сцены и скрипты жмутся в разы, а лежат несжатыми.
//
// ЗАЩИТА (версия 2). Содержимое И оглавление пакета зашифрованы (ChaCha20,
// ключ выводится из ключа движка и случайной соли каждого пакета), у каждого
// файла и у оглавления — контрольная сумма. Что это даёт:
//   • имена файлов и данные не видны ни блокнотом, ни архиватором;
//   • изменённый байт — это не «чуть другая» сцена, а отказ читать файл с
//     записью в лог: сломать игру правкой пакета нельзя, можно только
//     сделать её нерабочей — и это видно сразу.
// Честная оговорка: ключ живёт в плеере, и тот, кто разберёт исполняемый
// файл, пакет расшифрует. Это планка «нужен реверс-инжиниринг», а не
// математическая гарантия, — обещать иное было бы враньём.
//
// УСТРОЙСТВО (v2). Заголовок, данные, оглавление:
//
//   [Header]   'SPAK', версия, число записей, флаги, смещение и размер
//              оглавления, сумма оглавления, соль
//   [данные]   файлы подряд: сжатые deflate (если стало меньше), зашифрованы
//   [Оглавление] зашифровано: путь, смещение, размеры, флаги, сумма файла
//
// Пакеты версии 1 (без шифрования) читаются как прежде: шаблоны проектов и
// игры, собранные раньше, обязаны открываться.
//
// Оглавление в КОНЕЦ: при записи размеры кусков заранее неизвестны, а
// смещение оглавления лежит в заголовке — чтение всё равно одно
// позиционирование.
//
// Пути внутри пакета — ВСЕГДА UTF-8 через прямой слэш и относительно корня
// проекта ("scenes/main.sage"). Разделитель Windows или кодировка системы в
// файле означали бы, что пакет, собранный на одной машине, не читается на
// другой (а кириллическое имя папки — не читается нигде).
// ---------------------------------------------------------------------------
namespace sage::assets {

// Записывает пакет. Файлы с диска читаются ЛЕНИВО, в Save(): держать в памяти
// весь проект до записи значило бы на игре в гигабайт занять гигабайт памяти
// редактора, пока идёт сборка.
class PackWriter {
public:
    // Добавляет файл под указанным путём внутри пакета. Пустые данные
    // допустимы: пустой файл — тоже файл, и терять его при упаковке нельзя.
    void Add(const std::string& virtualPath, const std::vector<uint8_t>& data);
    // Файл с диска — прочитается при записи.
    void AddFile(const std::string& virtualPath, const std::filesystem::path& diskFile);
    // Добавляет всё содержимое каталога рекурсивно. Возвращает число файлов.
    // skipSuffixes — что не класть в пакет (например ".meta" — они нужны только
    // редактору, в игре по ним никто не ходит). prefix — путь внутри пакета,
    // под которым лежит каталог ("" — в корне).
    // skipDirs — каталоги внутри root, которые не едут в пакет целиком (папка
    // сборок: иначе каждая сборка везла бы в себе предыдущую игру).
    size_t AddDirectory(const std::filesystem::path& root,
                        const std::vector<std::string>& skipSuffixes = {},
                        const std::string& prefix = "",
                        const std::vector<std::filesystem::path>& skipDirs = {});

    // Ход записи: сколько файлов готово из скольких. Вернуть false — отменить
    // запись (файл пакета тогда удаляется: половина пакета хуже никакого).
    using Progress = std::function<bool(size_t done, size_t total)>;
    bool Save(const std::filesystem::path& file, const Progress& progress = {}) const;

    size_t Count() const { return m_entries.size(); }
    bool Has(const std::string& virtualPath) const;
    std::vector<std::string> Paths() const;
    // Почему не записалось — строкой для человека.
    const std::string& LastError() const { return m_error; }

private:
    struct Entry {
        std::string Path;
        std::vector<uint8_t> Data;
        std::filesystem::path Disk;   // непусто — читать отсюда при записи
    };
    std::vector<Entry> m_entries;
    mutable std::string m_error;
};

// Читает пакет. Держит открытым файл и оглавление; содержимое достаётся по
// требованию — грузить весь пакет в память значило бы обнулить смысл упаковки
// на большой игре.
class PackReader {
public:
    // Настраиваемая политика чтения, не пределы формата/движка. Большие игры
    // могут поднять бюджеты явно; обычный Mount защищён от allocation bombs.
    struct Limits {
        uint64_t Entries = 1000000;
        uint64_t IndexBytes = 64ull * 1024 * 1024;
        uint64_t StoredBytes = 512ull * 1024 * 1024;
        uint64_t OutputBytes = 512ull * 1024 * 1024;
        uint64_t TotalOutputBytes = 64ull * 1024 * 1024 * 1024;
        // Только для доверенных данных; проверки диапазонов остаются включены.
        static Limits Unlimited() {
            const auto max = std::numeric_limits<uint64_t>::max();
            return {max, max, max, max, max};
        }
    };
    bool Open(const std::filesystem::path& file);
    bool Open(const std::filesystem::path& file, const Limits& limits);
    bool IsOpen() const { return m_open; }

    bool Contains(const std::string& virtualPath) const;
    // Читает файл целиком. false — нет такого или пакет повреждён.
    bool Read(const std::string& virtualPath, std::vector<uint8_t>& out) const;
    // Both stored and expanded entry sizes are checked before allocation.
    bool Read(const std::string& virtualPath, std::vector<uint8_t>& out, size_t maxBytes) const;

    size_t Count() const { return m_index.size(); }
    // Все пути в пакете — нужно редактору («что попало в сборку») и тестам.
    std::vector<std::string> Paths() const;

    // Версия формата открытого пакета (1 — без шифрования, 2 — защищённый).
    uint32_t Version() const { return m_version; }

private:
    struct IndexEntry {
        uint64_t Offset = 0;
        uint64_t Stored = 0;    // сколько байт лежит в файле
        uint64_t Original = 0;  // сколько байт после распаковки
        bool Compressed = false;
        uint32_t Number = 0;    // номер записи — часть одноразового числа шифра
        uint64_t Hash = 0;      // сумма исходных байт (v2)
    };
    std::filesystem::path m_file;
    std::vector<std::pair<std::string, IndexEntry>> m_index;
    bool m_open = false;
    uint32_t m_version = 0;
    uint8_t m_key[32]{};
    uint8_t m_salt[16]{};
};

// ---------------------------------------------------------------------------
// Виртуальная файловая система: пакет, если он есть, иначе диск.
//
// ПОЧЕМУ ИМЕННО «ИНАЧЕ ДИСК», А НЕ ОДНО ИЗ ДВУХ. Разработка и игра — это два
// разных режима одного и того же кода. В редакторе никакого пакета нет и быть
// не должно: правка .lua обязана подхватываться сразу, а не после пересборки.
// В собранной игре пакет есть. Один и тот же загрузчик обязан работать в обоих,
// иначе половина кода движка окажется непроверенной ровно в том виде, в каком
// её увидит игрок.
//
// Диск имеет приоритет НИЖЕ пакета. Это важно: рядом с собранной игрой могут
// остаться файлы от прошлой сборки, и читать их вместо упакованных значило бы
// запускать вчерашнюю логику с сегодняшними данными.
// ---------------------------------------------------------------------------
namespace vfs {

// Монтирует пакет. Пустой путь или отсутствующий файл — просто «пакета нет»,
// и всё продолжает читаться с диска. Это не ошибка: так работает редактор.
// Каталог пакета запоминается: абсолютный путь внутри него («<игра>/assets/
// fonts/x.ttf» — так ищут файлы рядом с exe) находится в пакете как
// относительный.
bool Mount(const std::filesystem::path& packFile);
bool Mount(const std::filesystem::path& packFile, const PackReader::Limits& limits);
void Unmount();
bool Mounted();
uint64_t MountGeneration();

// Есть ли такой файл — в пакете или на диске.
bool Exists(const std::string& path);

// Перечисляет файлы в каталоге с нужным расширением (например все ".sage" в
// "scenes"). Нужно поиску главной сцены: когда проект лежит в пакете, каталога
// на диске нет вовсе, и directory_iterator по нему вернёт пустоту — то есть
// игра честно не найдёт ни одной сцены и не запустится.
std::vector<std::string> ListFiles(const std::string& directory, const std::string& extension);
// Подпапки каталога (только имена) — в пакете или на диске. Нужно поиску
// плагинов: plugins/<имя>/plugin.json лежит на уровень глубже, и ListFiles,
// который смотрит только в сам каталог, их не видит.
std::vector<std::string> ListDirs(const std::string& directory);

// Читает файл целиком. Сначала пакет, потом диск.
bool ReadFile(const std::string& path, std::vector<uint8_t>& out);
bool ReadFile(const std::string& path, std::vector<uint8_t>& out, size_t maxBytes);
// То же строкой — для текстовых форматов (.sage, .lua, .sagemat).
bool ReadText(const std::string& path, std::string& out);

// Путь внутри пакета для этого пути (пусто — в пакете такого нет или пакета
// нет вовсе). Абсолютный путь внутри каталога игры сводится к относительному.
std::string PackedKey(const std::string& path);

// КАРТИНКИ через stb — из пакета или с диска. Все загрузчики текстур идут
// сюда, а не в stbi_load(путь): тот открывает файл сам и о пакете не знает, и
// в собранной игре не грузилась НИ ОДНА текстура. Освобождать — stbi_image_free.
unsigned char* LoadImage(const std::string& path, int* width, int* height, int* channels,
                         int desiredChannels);
bool ImageInfo(const std::string& path, int* width, int* height, int* channels);

} // namespace vfs

} // namespace sage::assets
