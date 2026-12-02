#include "EditorHistory.h"

size_t EditorHistory::MemoryBytes() const {
    size_t bytes = m_pending.empty() ? 0 : m_pending.capacity() + 1;
    for (const auto& s : m_undo) bytes += s.capacity() + 1;
    for (const auto& s : m_redo) bytes += s.capacity() + 1;
    return bytes;
}

void EditorHistory::Trim(std::vector<std::string>& oldest) {
    auto& other = &oldest == &m_undo ? m_redo : m_undo;
    while (oldest.size() > kMaxEntries || (!oldest.empty() && MemoryBytes() > m_maxBytes))
        oldest.erase(oldest.begin());
    while (other.size() > kMaxEntries || (!other.empty() && MemoryBytes() > m_maxBytes))
        other.erase(other.begin());
}

void EditorHistory::PushSnapshot(std::string snapshot) {
    m_redo.clear(); // новая мутация обрывает ветку повторов
    // Пропущенный шаг нельзя перескочить последующим Undo: старую цепочку
    // тоже снимаем. Push всё равно сообщает о правке для MarkSceneDirty.
    if (snapshot.capacity() >= m_maxBytes) {
        Clear();
        return;
    }
    // Тот же снимок второй раз подряд — не новый шаг: поле сняло «до», и
    // секция по старой привычке сняла ещё раз то же самое. Иначе Ctrl+Z
    // тратился бы на шаг, который ничего не меняет.
    if (!m_undo.empty() && m_undo.back() == snapshot) return;
    if (m_undo.size() >= kMaxEntries) m_undo.erase(m_undo.begin());
    m_undo.push_back(std::move(snapshot));
    Trim(m_undo);
}

bool EditorHistory::Push() {
    if (!m_enabled) return false;
    PushSnapshot(m_capture());
    return true;
}

bool EditorHistory::Apply(const std::function<bool()>& change) {
    if (!m_enabled) {
        change();
        return false;
    }
    std::string before = m_capture();
    if (!change() || m_capture() == before) return false;
    PushSnapshot(std::move(before));
    return true;
}

void EditorHistory::CapturePending() {
    if (!m_enabled) return;
    m_pending = m_capture();
    m_hasPending = true;
    if (m_pending.capacity() >= m_maxBytes) {
        std::string{}.swap(m_pending);
    }
    Trim(m_undo);
}

bool EditorHistory::CommitPending() {
    if (!m_enabled || !m_hasPending) return false;
    if (m_pending.empty()) Clear();
    else {
        std::string snapshot;
        snapshot.swap(m_pending);
        m_hasPending = false;
        PushSnapshot(std::move(snapshot));
    }
    return true;
}

void EditorHistory::CollapseSince(size_t depth) {
    if (m_undo.size() > depth + 1) m_undo.erase(m_undo.begin() + (long)depth + 1, m_undo.end());
}

bool EditorHistory::Undo() {
    if (!m_enabled || m_undo.empty()) return false;
    std::string current = m_capture();
    // Нельзя откатывать, если обратный шаг не помещается даже отдельно.
    if (current.capacity() >= m_maxBytes) return false;
    m_redo.push_back(std::move(current));
    if (!m_restore(m_undo.back())) {
        m_redo.pop_back(); // откат не удался — историю не ломаем
        return false;
    }
    m_undo.pop_back();
    Trim(m_undo);
    return true;
}

bool EditorHistory::Redo() {
    if (!m_enabled || m_redo.empty()) return false;
    std::string current = m_capture();
    if (current.capacity() >= m_maxBytes) return false;
    m_undo.push_back(std::move(current));
    if (!m_restore(m_redo.back())) {
        m_undo.pop_back();
        return false;
    }
    m_redo.pop_back();
    Trim(m_redo);
    return true;
}

void EditorHistory::Clear() {
    m_undo.clear();
    m_redo.clear();
    std::string{}.swap(m_pending);
    m_hasPending = false;
}
