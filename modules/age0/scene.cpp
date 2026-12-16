#include <age0/scene.h>

#include <algorithm>

namespace age0 {

Scene::~Scene() {
    destroy();
}

Scene::Scene(Scene&& other) noexcept = default;
Scene& Scene::operator=(Scene&& other) noexcept = default;

bool Scene::create(Context& ctx, const SceneCreateInfo& info, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Scene::create requires a valid age0::Context");
        return false;
    }

    destroy();

    m_ctx  = ctx.internal_state();
    m_name = info.name;
    m_ecs  = std::make_unique<alib0::ecs::EntityManager>(info.entity_reserve, info.pool_reserve);
    m_enabled = true;
    return true;
}

void Scene::destroy() noexcept {
    m_render_systems.clear();
    m_update_systems.clear();
    m_ecs.reset();
    m_ctx.reset();
    m_name.clear();
    m_enabled = true;
}

bool Scene::valid() const noexcept {
    return m_ctx != nullptr && m_ecs != nullptr;
}

SystemId Scene::add_update_system(UpdateSystemFn fn, i32 order, std::string_view sys_name) {
    if (!fn) return 0;
    const SystemId id = ++m_next_system_id;
    UpdateEntry entry {
        .id    = id,
        .order = order,
        .name  = std::string(sys_name),
        .fn    = std::move(fn)
    };
    const auto it = std::upper_bound(
        m_update_systems.begin(),
        m_update_systems.end(),
        order,
        [](i32 ord, const UpdateEntry& e) { return ord < e.order; }
    );
    m_update_systems.insert(it, std::move(entry));
    return id;
}

SystemId Scene::add_render_system(RenderSystemFn fn, i32 order, std::string_view sys_name) {
    if (!fn) return 0;
    const SystemId id = ++m_next_system_id;
    RenderEntry entry {
        .id    = id,
        .order = order,
        .name  = std::string(sys_name),
        .fn    = std::move(fn)
    };
    const auto it = std::upper_bound(
        m_render_systems.begin(),
        m_render_systems.end(),
        order,
        [](i32 ord, const RenderEntry& e) { return ord < e.order; }
    );
    m_render_systems.insert(it, std::move(entry));
    return id;
}

bool Scene::remove_update_system(SystemId id) noexcept {
    if (id == 0) return false;
    const auto it = std::find_if(m_update_systems.begin(), m_update_systems.end(), [id](const UpdateEntry& e) {
        return e.id == id;
    });
    if (it == m_update_systems.end()) return false;
    m_update_systems.erase(it);
    return true;
}

bool Scene::remove_render_system(SystemId id) noexcept {
    if (id == 0) return false;
    const auto it = std::find_if(m_render_systems.begin(), m_render_systems.end(), [id](const RenderEntry& e) {
        return e.id == id;
    });
    if (it == m_render_systems.end()) return false;
    m_render_systems.erase(it);
    return true;
}

void Scene::update(f32 dt) {
    if (!valid() || !m_enabled || m_update_systems.empty()) return;
    const auto snapshot = m_update_systems;
    for (const auto& sys : snapshot) {
        if (sys.fn) sys.fn(*this, dt);
    }
}

void Scene::draw(RenderTarget& target) {
    if (!valid() || !m_enabled || !target.is_recording() || m_render_systems.empty()) return;
    const auto snapshot = m_render_systems;
    for (const auto& sys : snapshot) {
        if (sys.fn) sys.fn(*this, target);
    }
}

} // namespace age0
