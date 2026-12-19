#pragma once

#include <aui0/ui/handle.h>
#include <aui0/ui/canvas.h>
#include <alib0/data/reflect.h>
#include <charconv>
#include <cmath>
#include <experimental/scope>
#include <format>

namespace aui0::ui {
    enum class Dirty : std::uint8_t { None, Paint, Measure };
    struct PaintOutput {
        Visual visual {};
        VectorCanvas canvas {};
        // Explicit ownership also covers first writes equal to Visual defaults.
        struct Mask {
            bool background{}, border{}, border_width{}, radius{}, background_to{}, gradient_angle_deg{}, shadow{};
        } owns {};
    };

    template<class C>
    concept NativeComponent = std::default_initializable<typename C::Props> &&
        std::copy_constructible<typename C::Props> && std::equality_comparable<typename C::Props> &&
        std::is_nothrow_swappable_v<typename C::Props>;

    template<class C> struct ComponentDesc {
        using P = typename C::Props;
        bool (*validate)(const P&, alib0::Reporter) { nullptr };
        layout::Size (*measure)(const P&, float) noexcept { nullptr };
        void (*draw)(const P&, PaintOutput&) { nullptr };
        Dirty (*on_props_changed)(const P&, const P&) noexcept { nullptr };
        std::move_only_function<bool(UIHandle, alib0::Reporter)> install_backend {};
    };

namespace internal {
    using alib0::Data;
    using alib0::Reporter;
    template<class C> inline char component_token;

    struct Field {
        std::string_view name;
        bool required;
        Data (*read)(const void*);
        bool (*decode_into)(void*, const Data&, Reporter);
        Data (*literal)(std::string_view);
        bool (*valid)(const void*);
    };

    template<class T> Data literal(std::string_view text) {
        if constexpr (std::same_as<T,bool>) {
            if (text == "true" || text == "false") return Data(text == "true");
        } else if constexpr (std::is_arithmetic_v<T>) {
            if (text.empty()) return Data();
            auto end = text.data()+text.size();
            std::int64_t i{};
            if (std::from_chars(text.data(),end,i) == std::from_chars_result{end,{}}) return Data(i);
            double d{};
            if (std::from_chars(text.data(),end,d) == std::from_chars_result{end,{}}) return Data(d);
        }
        return Data(text);
    }

    template<class T> bool decode(T& out, const Data& d, Reporter rep) {
        auto* v = d.try_value();
        if constexpr (std::same_as<T,Data>) out = d;
        else if constexpr (std::same_as<T,Color>) {
            return v && v->is_string() && dsl::parse_color(v->as_string_view(),out);
        } else if constexpr (std::same_as<T,bool>) {
            if (!v || !v->is_bool()) return false;
            out = *d.try_to<bool>();
        } else if constexpr (std::is_arithmetic_v<T>) {
            if (!v || !(v->is_int() || v->is_float())) return false;
            if constexpr (std::is_integral_v<T>) {
                if (v->is_int()) {
                    auto i = *d.try_to<std::int64_t>();
                    if (!std::in_range<T>(i)) return false;
                    out = static_cast<T>(i);
                    return true;
                }
            }
            double x = *d.try_to<double>();
            if (!std::isfinite(x)) return false;
            if constexpr (std::is_integral_v<T>) {
                const double limit = std::ldexp(1.,std::numeric_limits<T>::digits);
                if (std::trunc(x)!=x || x >= limit || x < (std::is_signed_v<T> ? -limit : 0.)) return false;
            } else if (std::abs(x)>std::numeric_limits<T>::max()) return false;
            out = static_cast<T>(x);
        } else {
            if constexpr (std::same_as<T,std::string> || std::is_enum_v<T>)
                if (!v || !v->is_string()) return false;
            return alib0::from_data(out,d,rep);
        }
        return true;
    }

    template<class P, std::meta::info M> consteval Field build_field() {
        return []() consteval {
            try {
                using T = decltype(std::declval<P&>().[:M:]);
                static_assert(!std::is_pointer_v<T> && !std::is_reference_v<T> && !std::is_const_v<T> &&
                    !std::same_as<T,std::string_view> && std::equality_comparable<T> && !std::meta::is_bit_field(M));
                return Field{alib0::internal::member_mapped_name<M>(),
                    alib0::internal::entity_has_tag_type<M>(^^alib0::attr::RequiredTag),
                    [](const void* p) -> Data {
                        const auto& value = static_cast<const P*>(p)->[:M:];
                        if constexpr (std::same_as<T,Color>)
                            return Data(std::format("#{:02X}{:02X}{:02X}{:02X}",value.r,value.g,value.b,value.a));
                        else if constexpr (std::same_as<T,Data>) return value;
                        else return alib0::to_data(value);
                    },
                    [](void* p, const Data& d, Reporter rep) { return decode(static_cast<P*>(p)->[:M:],d,rep); },
                    literal<T>,
                    [](const void* p) {
                        if constexpr (std::floating_point<T>) return std::isfinite(static_cast<const P*>(p)->[:M:]);
                        else if constexpr (std::is_enum_v<T>) return !alib0::enum_name(static_cast<const P*>(p)->[:M:],{}).empty();
                        else if constexpr (std::same_as<T,std::uint64_t>)
                            return std::in_range<std::int64_t>(static_cast<const P*>(p)->[:M:]);
                        else return true;
                    }};
            } catch (const std::meta::exception&) { throw "aui0: invalid Props field"; }
        }();
    }

    template<class P> consteval auto fields_of() {
        return []() consteval {
            try {
                static constexpr auto members = std::define_static_array(std::meta::nonstatic_data_members_of(
                    ^^P,std::meta::access_context::current()));
                struct Fields { std::array<Field,members.size()> items{}; std::size_t size{}; } out;
                template for (constexpr auto m : members) {
                    if constexpr (std::meta::is_public(m) && std::meta::has_identifier(m) &&
                        !alib0::internal::entity_has_skip<m>(alib0::attr::Scope::Serialize) &&
                        !alib0::internal::entity_has_skip<m>(alib0::attr::Scope::Deserialize)) {
                        constexpr auto field = build_field<P,m>();
                        for (std::size_t i=0; i<out.size; ++i)
                            if (out.items[i].name == field.name) throw "aui0: duplicate Props name";
                        out.items[out.size++] = field;
                    }
                }
                return out;
            } catch (const std::meta::exception&) { throw "aui0: invalid Props metadata"; }
        }();
    }

    struct Schema {
        std::span<const Field> fields;
        bool measured{};
        UIHandle (*create)(Context&,UIHandle,const Data&,layout::Style,Reporter);
        const void* (*read)(UIHandle);
        bool (*patch)(UIHandle,const Field*,const Data&,Reporter);
        const Field* find(std::string_view key) const noexcept {
            for (auto& f : fields) if (f.name == key) return &f;
            return nullptr;
        }
        bool decode_patch(void*,const Data&,bool,Reporter) const;
    };
    template<class C> struct TypedSchema : Schema { ComponentDesc<C> desc; };
    template<class C> struct NativeState {
        typename C::Props value;
        const TypedSchema<C>* schema;
        std::uint64_t revision{};
        bool editing{};
    };
    struct NativeLink {
        const Schema* schema;
        Visual base{}, painted{};
        PaintOutput::Mask owns{};
        std::optional<Visual> override_visual{};
        Visual compose() const noexcept;
        void publish(UIHandle,PaintOutput&) noexcept;
    };

    template<class C> bool validate(const TypedSchema<C>& s, const typename C::Props& p, Reporter rep) {
        for (auto& f : s.fields) if (!f.valid(&p)) {
            rep.report(alib0::ErrorDsl::Syntax,"invalid component field '{}'",f.name);
            return false;
        }
        if (!s.desc.validate || s.desc.validate(p,rep)) return true;
        rep.report(alib0::ErrorDsl::Syntax,"component validation failed");
        return false;
    }

    template<class C,class Fn> bool commit(UIHandle h, Fn&& edit, Reporter rep) {
        using State = NativeState<C>;
        auto* state = h.get<State>();
        if (!state || state->editing || h.context()->retiring(h.entity())) return false;
        auto* schema = state->schema;
        auto revision = state->revision;
        state->editing = true;
        std::experimental::scope_exit unlock([&]{ if (auto* s = h.get<State>()) s->editing = false; });
        try {
            auto draft = state->value;
            if (!edit(draft) || !validate(*schema,draft,rep)) return false;
            auto current = [&] {
                state = h.get<State>();
                auto* link = h.get<NativeLink>();
                return state && state->schema == schema && state->revision == revision && link &&
                    link->schema == schema && !h.context()->retiring(h.entity());
            };
            if (!current()) return false;
            if (draft == state->value) return true;
            const auto& d = schema->desc;
            auto dirty = d.on_props_changed ? d.on_props_changed(state->value,draft) :
                (d.measure ? Dirty::Measure : Dirty::Paint);
            PaintOutput output;
            if (dirty != Dirty::None && d.draw) d.draw(draft,output);
            if (!current() || !h.get<Visual>() || (d.draw && !h.get<VectorCanvas>())) return false;
            // Damage queues may allocate or reject edits outside the idle phase.
            // Queue once before the no-throw publish so failure leaves state intact.
            if (dirty == Dirty::Measure && !h.context()->invalidate_measure(h.raw())) return false;
            if (dirty == Dirty::Paint && !h.context()->invalidate_paint(h.raw())) return false;
            using std::swap;
            swap(state->value,draft);
            if (dirty != Dirty::None && d.draw) h.get<NativeLink>()->publish(h,output);
            ++state->revision;
            return true;
        } catch (...) {
            rep.report(alib0::ErrorDsl::Syntax,"component edit failed");
            return false;
        }
    }
}

    template<class C> inline const typename C::Props* UIHandle::props() const noexcept {
        auto* s = get<internal::NativeState<C>>();
        return s ? &s->value : nullptr;
    }
    template<class C,class Fn> bool UIHandle::edit_props(Fn&& edit, alib0::Reporter rep) const {
        return internal::commit<C>(*this,[&](auto& p) { std::invoke(std::forward<Fn>(edit),p); return true; },rep);
    }

    template<class C> bool Context::register_component(std::string_view tag, ComponentDesc<C> desc, alib0::Reporter rep) {
        static_assert(NativeComponent<C>);
        using namespace internal;
        using P = typename C::Props;
        static constexpr auto fields = fields_of<P>();
        auto schema = std::make_shared<TypedSchema<C>>();
        schema->fields = {fields.items.data(),fields.size};
        schema->measured = desc.measure != nullptr;
        schema->desc = std::move(desc);
        schema->read = [](UIHandle h) -> const void* { return h.props<C>(); };
        schema->create = [](Context& ctx, UIHandle parent,const Data& obj,layout::Style style,Reporter r) {
            P p{};
            auto* s = ctx.m_component_types.at(&component_token<C>);
            if (!s->decode_patch(&p,obj,true,r)) return UIHandle{};
            return ctx.create_component<C>(parent,std::move(p),style,r);
        };
        schema->patch = [](UIHandle h,const Field* f,const Data& data,Reporter r) {
            return commit<C>(h,[&](P& p) {
                if (!f) return h.get<NativeLink>()->schema->decode_patch(&p,data,false,r);
                if (f->decode_into(&p,data,r)) return true;
                r.report(alib0::ErrorDsl::Syntax,"invalid component field '{}'",f->name);
                return false;
            },r);
        };
        return register_schema(tag,&component_token<C>,std::move(schema),rep);
    }

    template<class C> UIHandle Context::create_component(UIHandle parent,typename C::Props props,
                                                         layout::Style style,alib0::Reporter rep) {
        using namespace internal;
        using State = NativeState<C>;
        auto it = m_component_types.find(&component_token<C>);
        if (it == m_component_types.end() || parent.context()!=this || !parent.raw()) return {};
        auto* schema = static_cast<TypedSchema<C>*>(it->second);
        auto& d = schema->desc;
        UIHandle h;
        try {
            if (!validate(*schema,props,rep)) return {};
            PaintOutput output;
            if (d.draw) d.draw(props,output);
            if (!parent.raw() || retiring(parent.entity())) return {};
            h = handle(create(content_node(parent.raw()),style));
            if (!h) return {};
            h.attach<State>(State{std::move(props),schema});
            h.attach<NativeLink>(NativeLink{schema});
            h.attach<Visual>();
            if (d.draw) {
                h.attach<VectorCanvas>();
                h.get<NativeLink>()->publish(h,output);
            }
            if (d.measure) h.raw()->data.base()->measure_fn = [](alib0::ecs::EntityWrapper w,float width) noexcept {
                auto* s = w.get_raw<State>();
                if (!s) return layout::Size{};
                if (!std::isfinite(width) || width<0) width = std::numeric_limits<float>::max();
                auto size = s->schema->desc.measure(s->value,width);
                auto clean = [](float x){ return std::isfinite(x) && x>0 ? x : 0.f; };
                return layout::Size{clean(size.width),clean(size.height)};
            };
            if (!d.install_backend || d.install_backend(h,rep)) return h.valid() ? h : UIHandle{};
        } catch (...) {
            if (h) h.remove();
            rep.report(alib0::ErrorDsl::Syntax,"component creation failed");
            return {};
        }
        if (h) h.remove();
        return {};
    }
} // namespace aui0::ui
