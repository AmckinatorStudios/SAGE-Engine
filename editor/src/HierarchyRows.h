#pragma once

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <unordered_map>
#include <vector>

#include "sage/scene/Scene.h"

namespace sage::editor {

// Порядок всех раскрытых строк хранится отдельно от видимого окна: Shift и
// drag-drop должны учитывать и строки, которые сейчас за краем прокрутки.
class HierarchyRows {
public:
    struct Row {
        entt::entity Entity;
        int Id;
        int Depth;
        int Parent;
        int LastChild = -1;
        bool HasChildren = false;
    };

    bool Refresh(const Scene& scene) {
        const auto life = scene.Registry().ctx().get<SceneLifetime>().Alive;
        const bool sameScene = !m_life.expired() && !m_life.owner_before(life) && !life.owner_before(m_life);
        if (!sameScene) {
            m_expanded.clear();
            m_life = life;
            m_dirty = true;
        }
        if (!m_dirty && m_revision == scene.HierarchyRevision()) return false;
        m_revision = scene.HierarchyRevision();
        m_dirty = false;
        m_rows.clear();
        m_order.clear();
        m_indices.clear();
        m_lastRoot = -1;

        struct Pending { entt::entity Entity; int Depth; int Parent; };
        std::vector<Pending> pending;
        const auto roots = scene.Roots();
        for (auto it = roots.rbegin(); it != roots.rend(); ++it) pending.push_back({*it, 0, -1});
        const auto& reg = scene.Registry();
        while (!pending.empty()) {
            const Pending node = pending.back();
            pending.pop_back();
            if (!reg.all_of<IdComponent, NameComponent>(node.Entity)) continue;
            auto kids = scene.ChildrenOf(node.Entity);
            const bool isInterface = reg.all_of<sage::ui::InterfaceComponent>(node.Entity);
            kids.erase(std::remove_if(kids.begin(), kids.end(), [&](entt::entity e) {
                return !reg.all_of<IdComponent, NameComponent>(e) ||
                       (isInterface && reg.all_of<sage::ui::Element>(e));
            }), kids.end());
            const int index = (int)m_rows.size();
            const int id = reg.get<IdComponent>(node.Entity).Id;
            m_rows.push_back({node.Entity, id, node.Depth, node.Parent, -1, !kids.empty()});
            m_order.push_back(id);
            m_indices.emplace(id, index);
            if (node.Parent >= 0) m_rows[(size_t)node.Parent].LastChild = index;
            else m_lastRoot = index;
            if (Expanded(id))
                for (auto it = kids.rbegin(); it != kids.rend(); ++it)
                    pending.push_back({*it, node.Depth + 1, index});
        }
        // Удалённые ID не должны удерживать память или раскрывать новый объект
        // с тем же ID после его повторного создания.
        for (auto it = m_expanded.begin(); it != m_expanded.end(); ) {
            if (!reg.valid(*it)) it = m_expanded.erase(it);
            else ++it;
        }
        return true;
    }

    bool Expanded(int id) const {
        const int index = IndexOf(id);
        return index >= 0 && m_expanded.count(m_rows[(size_t)index].Entity) != 0;
    }
    void SetExpanded(int id, bool expanded) {
        const int index = IndexOf(id);
        if (index < 0) return;
        const auto entity = m_rows[(size_t)index].Entity;
        if (expanded) m_expanded.insert(entity);
        else m_expanded.erase(entity);
        m_dirty = true;
    }
    const std::vector<Row>& Rows() const { return m_rows; }
    const std::vector<int>& Order() const { return m_order; }
    int LastRoot() const { return m_lastRoot; }
    int IndexOf(int id) const {
        const auto it = m_indices.find(id);
        return it == m_indices.end() ? -1 : it->second;
    }

private:
    std::weak_ptr<const void> m_life;
    uint64_t m_revision = 0;
    bool m_dirty = true;
    int m_lastRoot = -1;
    std::unordered_set<entt::entity> m_expanded;
    std::vector<Row> m_rows;
    std::vector<int> m_order;
    std::unordered_map<int, int> m_indices;
};

} // namespace sage::editor
