#pragma once

/// @file alib0/lua/stack.h
/// @brief Lua 栈 RAII 守卫、无 RTTI 类型标签与 Userdata 托管/非托管包装盒。
///
/// 设计参考：
/// - `StackGuard` 与 `UserdataBox` 的托管/引用双模式布局参考了 Sol2 (v3) 的栈平衡与 userdata 抽象；
/// - 借助 `-fno-rtti` 友好的静态地址标签（`type_tag<T>()`），无需 `typeid` 即可唯一标识类型元表。

#include <alib0/lua/compat.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace alib0 {

    namespace lua {

        /// 非拥有 C++ 对象指针包装：以 Usertype 引用语义暴露给 Lua（`__gc` 不释放 C++ 内存）
        template<class T>
        struct RefPtr {
            T* ptr { nullptr };

            constexpr RefPtr() noexcept = default;
            constexpr explicit RefPtr(T* p) noexcept : ptr(p) {}
            constexpr explicit RefPtr(T& ref) noexcept : ptr(&ref) {}

            [[nodiscard]] constexpr bool valid() const noexcept { return ptr != nullptr; }
            [[nodiscard]] constexpr T* get() const noexcept { return ptr; }
        };

        template<class T>
        RefPtr(T*) -> RefPtr<T>;
        template<class T>
        RefPtr(T&) -> RefPtr<T>;

        /// RAII Lua 栈高度守卫：离开作用域自动恢复栈顶，杜绝异常或错误返回导致的栈槽泄漏
        class StackGuard {
        public:
            explicit StackGuard(lua_State* L, int expected_delta = 0) noexcept
                : L_(L)
                , base_top_(L ? lua_gettop(L) : 0)
                , expected_delta_(expected_delta) {}

            StackGuard(const StackGuard&) = delete;
            StackGuard& operator=(const StackGuard&) = delete;

            ~StackGuard() noexcept {
                if (L_ && active_) {
                    lua_settop(L_, base_top_ + expected_delta_);
                }
            }

            void release() noexcept { active_ = false; }
            [[nodiscard]] int base_top() const noexcept { return base_top_; }

        private:
            lua_State* L_ { nullptr };
            int base_top_ { 0 };
            int expected_delta_ { 0 };
            bool active_ { true };
        };

    } // namespace lua

    namespace internal::lua {

        /// 编译期唯一类型地址标签（无 RTTI，用于 Registry 中索引 `T` 的 Usertype metatable）
        template<class T>
        [[nodiscard]] inline const void* type_tag() noexcept {
            using CleanT = std::remove_cvref_t<T>;
            static constexpr char kTag = 0;
            (void)sizeof(CleanT);
            return &kTag;
        }

        /// Userdata 头部布局：统一承载 Lua 托管对象（placement-new）与 C++ 非拥有指针
        template<class T>
        struct alignas(alignof(T) > alignof(void*) ? alignof(T) : alignof(void*)) UserdataBox {
            T* ptr { nullptr };
            bool owned { false };
            alignas(T) unsigned char storage[sizeof(T)];

            template<class... Args>
            T* construct_owned(Args&&... args) {
                ptr = ::new (static_cast<void*>(storage)) T(std::forward<Args>(args)...);
                owned = true;
                return ptr;
            }

            void bind_borrowed(T* p) noexcept {
                ptr = p;
                owned = false;
            }

            void destroy() noexcept {
                if (owned && ptr) {
                    ptr->~T();
                    ptr = nullptr;
                    owned = false;
                }
            }
        };

        /// 检查栈索引 `idx` 是否为类型 `T` 的已注册 Userdata，若是则返回其指针，否则返回 `nullptr`
        template<class T>
        [[nodiscard]] inline T* try_get_userdata(lua_State* L, int idx) noexcept {
            if (lua_type(L, idx) != LUA_TUSERDATA) {
                return nullptr;
            }
            if (!lua_getmetatable(L, idx)) {
                return nullptr;
            }
            lua_pushlightuserdata(L, const_cast<void*>(type_tag<T>()));
            lua_rawget(L, LUA_REGISTRYINDEX);
            const bool match = (lua_rawequal(L, -1, -2) != 0);
            lua_pop(L, 2);
            if (!match) {
                return nullptr;
            }
            auto* box = static_cast<UserdataBox<std::remove_cvref_t<T>>*>(lua_touserdata(L, idx));
            return box ? box->ptr : nullptr;
        }

        /// 将 `T` 作为已注册 Usertype 压入栈（若类型未注册返回 false）
        template<class T, class... Args>
        [[nodiscard]] inline bool push_owned_userdata(lua_State* L, Args&&... args) {
            using CleanT = std::remove_cvref_t<T>;
            if (!push_metatable(L, type_tag<CleanT>())) {
                return false;
            }
            // 栈顶为 metatable
            void* mem = new_userdata(L, sizeof(UserdataBox<CleanT>));
            auto* box = ::new (mem) UserdataBox<CleanT>{};
            try {
                box->construct_owned(std::forward<Args>(args)...);
            } catch (...) {
                lua_pop(L, 2); // 弹出 userdata 与 metatable
                throw;
            }
            lua_insert(L, -2); // [userdata, metatable]
            lua_setmetatable(L, -2); // [userdata]
            return true;
        }

        /// 将非拥有指针 `RefPtr<T>` 压入栈（若类型未注册返回 false）
        template<class T>
        [[nodiscard]] inline bool push_borrowed_userdata(lua_State* L, T* ptr) {
            using CleanT = std::remove_cvref_t<T>;
            if (!ptr) {
                lua_pushnil(L);
                return true;
            }
            if (!push_metatable(L, type_tag<CleanT>())) {
                return false;
            }
            void* mem = new_userdata(L, sizeof(UserdataBox<CleanT>));
            auto* box = ::new (mem) UserdataBox<CleanT>{};
            box->bind_borrowed(const_cast<CleanT*>(ptr));
            lua_insert(L, -2);
            lua_setmetatable(L, -2);
            return true;
        }

    } // namespace internal::lua

} // namespace alib0
