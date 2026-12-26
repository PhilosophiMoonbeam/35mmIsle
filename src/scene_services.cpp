#include "scene_services.hpp"
#include "menu_scene_bridge.h"
#include "borrowed_model_kernel.hpp"
#include "source_factory_resources.h"
#include "sound_ramp_source.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <new>
#include <stdexcept>

namespace isle::scene {
namespace {
save::GameSession& require_save(::isle::game::State& state) {
    auto* session = state.save();
    if (session == nullptr) throw std::invalid_argument("scene Services requires initialized persistent State");
    return *session;
}
}
struct Services::Impl {
    struct ObjectRecord;
    struct SpriteRecord {
        SpriteRecord* next = nullptr;
        ObjectRecord* owner = nullptr;
        SpriteRecord* parent = nullptr;
        SpriteRecord* child = nullptr;
        SpriteRecord* child_tail = nullptr;
        SpriteRecord* sibling = nullptr;
        IsleSprite prepared{};
        IsleGameSprite* sprite = nullptr;
        const IsleSprite* local = nullptr;
        std::size_t resource = 0;
        std::uint64_t generation = 0;
    };
    struct ObjectRecord {
        ObjectRecord* next = nullptr;
        ObjectRecord* draw_next = nullptr;
        ObjectRecord* dispatch_owner = nullptr;
        Impl* owner = nullptr;
        IsleGameObject* object = nullptr;
        SpriteRecord* sprites = nullptr;
        SpriteRecord* sprite_tail = nullptr;
        SpriteRecord* roots = nullptr;
        SpriteRecord* root_tail = nullptr;
        IsleGameCommandQueue commands{};
        IsleGameCommandHandler handler = nullptr;
        void* handler_user = nullptr;
        IsleGameCommandHandler command_queued = nullptr;
        void* command_queued_user = nullptr;
        RenderMetadata render{};
        ObjectLifecycle lifecycle{};
        ObjectLifecycle lifecycle_observer{};
        std::span<IsleGameObject** const> source_fields{};
        SourceBorrows source_borrows{};
        bool source_registered = false;
        bool drawing = false, deleting = false, dispatching = false, retired = false, native_retiring = false;
        bool native_commands = false;
    };
    Services& s;
    isle_arena& arena;
    ResourceView resources;
    ::isle::menu::model::CameraBasisState camera_basis{};
    ObjectRecord *objects = nullptr, *free_objects = nullptr, *draws = nullptr;
    SpriteRecord* free_sprites = nullptr;
    std::size_t prepared_objects = 0;
    IsleGameCommandPool commands{};
    IsleSoundRampSource sound{};
    std::span<IsleSoundRampBinding> sound_bindings;
    ::isle::screen_transition::Owner transition;
    bool exit = false;
    bool destroying = false;
    std::int32_t result = 0;
    char error[512]{};

    explicit Impl(Services& services, isle_arena& storage, ResourceView view)
        : s(services), arena(storage), resources(view), transition(services) {
        commands.arena = &arena;
    }
    void initialize() {
        const auto& setup = resources.pools;
        for (const auto& resource : resources.sprites)
            if (!resource.sprite) { s.fail("scene resource view contains an uninitialized sprite"); return; }
        if (!s.check(isle_menu_reserve_pools(s.game, &arena, setup.objects, setup.processes,
                setup.sprites, setup.cameras, setup.matrices), "scene initial native pools")) return;
        for (std::size_t i = 0; i < setup.objects; ++i) {
            auto* entry = allocate<ObjectRecord>();
            if (entry == nullptr) return;
            entry->next = free_objects;
            free_objects = entry;
        }
        for (std::size_t i = 0; i < setup.sprites; ++i) {
            auto* entry = allocate<SpriteRecord>();
            if (entry == nullptr) return;
            entry->next = free_sprites;
            free_sprites = entry;
        }
        // The Original calendar is Game-global, not one copy per Services.
        // Secondary object owners borrow the actual existing association.
        if (isle_sound_ramp_source_current(s.game)) return;
        const auto capacity = std::max<std::size_t>(10, setup.objects);
        if (capacity > SIZE_MAX / sizeof(IsleSoundRampBinding)) {
            s.fail("Original sound binding capacity overflow");
            return;
        }
        isle_span storage{};
        if (isle_arena_allocate(&arena, capacity * sizeof(IsleSoundRampBinding),
                alignof(IsleSoundRampBinding), &storage) != ISLE_OK) {
            s.fail("Original sound binding arena exhausted");
            return;
        }
        auto* bindings = static_cast<IsleSoundRampBinding*>(static_cast<void*>(storage.data));
        for (std::size_t i = 0; i < capacity; ++i) ::new (static_cast<void*>(bindings + i)) IsleSoundRampBinding{};
        sound_bindings = {bindings, capacity};
        const IsleSoundRampNative native{sound_publish, sound_reconcile, sound_erase,
            sound_joined, sound_release, sound_write};
        s.check(isle_sound_ramp_source_initialize(&sound, s.game, this, 1, native,
            bindings, capacity), "Original sound calendar initialization");
    }
    template<class T> T* allocate() noexcept {
        isle_span storage{};
        if (isle_arena_allocate(&arena, sizeof(T), alignof(T), &storage) != ISLE_OK) {
            s.fail("menu native bookkeeping arena exhausted");
            return nullptr;
        }
        return ::new (static_cast<void*>(storage.data)) T{};
    }
    IsleGameResult take_object_record(ObjectRecord*& output) noexcept {
        output = free_objects;
        if (output) {
            free_objects = output->next;
            output->next = nullptr;
            return ISLE_GAME_OK;
        }
        if (commands.fixed_capacity) return ISLE_GAME_EXHAUSTED;
        isle_span storage{};
        if (isle_arena_allocate(&arena,sizeof(ObjectRecord),alignof(ObjectRecord),&storage) != ISLE_OK)
            return ISLE_GAME_EXHAUSTED;
        output = ::new (static_cast<void*>(storage.data)) ObjectRecord{};
        return ISLE_GAME_OK;
    }
    void recycle_object_record(ObjectRecord* entry) noexcept {
        *entry = ObjectRecord{};
        entry->next = free_objects;
        free_objects = entry;
    }
    void initialize_object_record(ObjectRecord& entry) noexcept {
        entry.owner = this;
        entry.commands.acquire = acquire_source;
        entry.commands.release = release_source;
        entry.commands.borrow_user = this;
    }
    IsleGameResult publish_object_record(ObjectRecord& entry) noexcept {
        entry.next = objects;
        objects = &entry;
        auto result = isle_game_object_set_retire_callback(s.game,entry.object,retired,&entry);
        if (result == ISLE_GAME_OK)
            result = isle_game_object_set_pre_retire_callback(s.game,entry.object,retiring,&entry);
        s.check(result,"scene native retirement callbacks");
        return result;
    }
    ObjectRecord* find(IsleGameObject* object) noexcept {
        if (object == nullptr) object = isle_menu_current_object(s.game);
        for (auto* entry = objects; entry != nullptr; entry = entry->next)
            if (entry->object == object) return entry;
        return nullptr;
    }
    ObjectRecord* lifecycle_record(IsleGameObject* object) noexcept {
        auto* record = find(object);
        if (record == nullptr || record->deleting || record->retired) {
            s.fail("scene lifecycle owner is unregistered or retiring");
            return nullptr;
        }
        IsleGameObjectMetadata metadata{};
        const auto validation = isle_game_object_metadata(s.game, record->object, &metadata);
        if (validation != ISLE_GAME_OK) {
            s.check(validation, "scene lifecycle owner validation");
            return nullptr;
        }
        return record;
    }
    SpriteRecord* find_sprite(IsleGameSprite* sprite) noexcept {
        if (sprite == nullptr) return nullptr;
        for (auto* object = objects; object != nullptr; object = object->next) {
            if (object->deleting || object->retired) continue;
            for (auto* entry = object->sprites; entry != nullptr; entry = entry->next)
                if (entry->sprite == sprite) return entry;
        }
        return nullptr;
    }
    void clear_sprites(ObjectRecord& owner) noexcept {
        while (owner.sprites != nullptr) {
            auto* record = owner.sprites;
            owner.sprites = record->next;
            *record = SpriteRecord{};
            record->next = free_sprites;
            free_sprites = record;
        }
        owner.sprite_tail = owner.roots = owner.root_tail = nullptr;
    }
    SpriteRecord* attach_sprite(ObjectRecord& owner, SpriteRecord* parent, SpriteRecord* after,
        std::size_t resource, const IsleSprite& initial, std::uint64_t generation) noexcept {
        if (lifecycle_record(owner.object) == nullptr) return nullptr;
        if (!free_sprites && commands.fixed_capacity) {
            s.fail("scene native sprite capacity exhausted");
            return nullptr;
        }
        auto* record = free_sprites;
        if (record != nullptr) free_sprites = record->next;
        else record = allocate<SpriteRecord>();
        if (record == nullptr) return nullptr;
        *record = SpriteRecord{};
        if (!s.check(isle_game_add_sprite(s.game, owner.object, &initial, &record->sprite),
                     "scene sprite attachment")) {
            record->next = free_sprites;
            free_sprites = record;
            return nullptr;
        }
        record->owner = &owner;
        record->parent = parent;
        record->resource = resource;
        record->generation = generation;
        if (owner.sprite_tail != nullptr) owner.sprite_tail->next = record;
        else owner.sprites = record;
        owner.sprite_tail = record;
        auto*& head = parent ? parent->child : owner.roots;
        auto*& tail = parent ? parent->child_tail : owner.root_tail;
        if (after != nullptr) {
            record->sibling = after->sibling;
            after->sibling = record;
            if (tail == after) tail = record;
        } else {
            if (tail != nullptr) tail->sibling = record;
            else head = record;
            tail = record;
        }
        return record;
    }
    const IsleSprite* resource_initial(std::uint32_t identity, std::size_t& index) noexcept {
        const auto bank = resources.sprites;
        index = 0;
        while (index < bank.size() && bank[index].identity != identity) ++index;
        if (index == bank.size()) { s.fail("unknown menu sprite resource identity"); return nullptr; }
        const auto* initial = bank[index].sprite.view();
        if (initial == nullptr) s.fail("scene sprite resource is uninitialized");
        return initial;
    }
    static SpriteRecord* next_sprite(SpriteRecord* record, bool children) noexcept {
        if (children && record->child != nullptr) return record->child;
        while (record->sibling == nullptr && record->parent != nullptr) record = record->parent;
        return record->sibling;
    }
    bool prepare_sprites(std::size_t capacity) noexcept {
        if (s.failed()) return false;
        if (capacity < s.sprite_count()) { s.fail("scene sprite draw destination too small"); return false; }
        // Validate all actual attachments, including pruned descendants, before
        // touching any prepared snapshot or publishing an output element.
        for (auto* owner = draws; owner != nullptr; owner = owner->draw_next) {
            if (owner->deleting || isle_menu_object_hidden(s.game, owner->object)) continue;
            for (auto* record = owner->sprites; record != nullptr; record = record->next) {
                record->local = s.view(record->sprite);
                if (record->local == nullptr) return false;
            }
        }
        for (auto* owner = draws; owner != nullptr; owner = owner->draw_next) {
            if (owner->deleting || isle_menu_object_hidden(s.game, owner->object)) continue;
            for (auto* record = owner->roots; record != nullptr;) {
                // Preflight proved every view; native locals are never changed.
                record->prepared = *record->local;
                auto& value = record->prepared;
                const bool visible = !(value.attr & ISLE_SP_HIDDEN);
                if (visible && record->parent != nullptr) {
                    const auto& parent = record->parent->prepared;
                    isle_sprite_move(&value, static_cast<std::int32_t>(value.x) + parent.x,
                                     static_cast<std::int32_t>(value.y) + parent.y);
                    if (!(value.attr & 0x4000)) {
                        value.red = static_cast<std::uint8_t>((value.red * parent.red) / 255);
                        value.green = static_cast<std::uint8_t>((value.green * parent.green) / 255);
                        value.blue = static_cast<std::uint8_t>((value.blue * parent.blue) / 255);
                        value.alpha = static_cast<std::uint8_t>((value.alpha * parent.alpha) / 255);
                    }
                }
                // Window consumes this hierarchy-only bit; the raster producer
                // must see only its own supported native sprite attributes.
                value.attr &= ~0x4000;
                record = next_sprite(record, visible);
            }
        }
        return true;
    }
    static void default_update(IsleGameObject*, void* user) noexcept {
        auto* entry = static_cast<ObjectRecord*>(user);
        entry->owner->s.process_commands(entry->object);
    }
    static void* acquire_source(IsleGameObject* source, void* user) noexcept {
        auto& self = *static_cast<Impl*>(user);
        auto* entry = source ? self.find(source) : nullptr;
        if (!entry || !entry->source_registered) return nullptr;
        ++entry->source_borrows.queued;
        return entry;
    }
    static void release_source(void* token, void*) noexcept {
        auto& entry = *static_cast<ObjectRecord*>(token);
        if (!entry.source_borrows.queued) entry.owner->s.fail("scene queued source borrow corruption");
        else --entry.source_borrows.queued;
    }
    void close_source_fields(ObjectRecord& entry) noexcept {
        for (auto** field : entry.source_fields) {
            if (!*field) continue;
            auto* sender = find(*field);
            if (!sender || !sender->source_registered || !sender->source_borrows.fields)
                s.fail("scene canonical source field borrow corruption");
            else --sender->source_borrows.fields;
            *field = nullptr;
        }
    }
    void close_dispatch(ObjectRecord& entry, int current_callback_frame) noexcept {
        isle_game_commands_abort(s.game,&commands,&entry.commands,current_callback_frame);
        entry.dispatching = false;
        entry.dispatch_owner = nullptr;
    }
    static void owned_command_fault(void* context) noexcept {
        auto& entry = *static_cast<ObjectRecord*>(context);
        // The native C fault path disarms before calling this returning leaf.
        // Do not query faulted native access or depend on an abandoned C frame.
        entry.owner->close_dispatch(entry,1);
    }
    static void retiring(IsleGameObject* object, void* user) noexcept {
        auto* entry = static_cast<ObjectRecord*>(user);
        entry->deleting = true;
        entry->native_retiring = true;
        // Close this receiver's owned references, not references in other live
        // receivers: ordinary 21/22 remain visible at their real FIFO positions.
        entry->owner->close_source_fields(*entry);
        isle_game_commands_release(&entry->owner->commands, &entry->commands);
        if (entry->lifecycle_observer.retiring != nullptr)
            entry->lifecycle_observer.retiring(object, entry->lifecycle_observer.user);
        if (entry->lifecycle.retiring != nullptr)
            entry->lifecycle.retiring(object, entry->lifecycle.user);
    }
    static void retired(IsleGameObject* object, void* user) noexcept {
        auto* entry = static_cast<ObjectRecord*>(user);
        entry->retired = true;
        if (entry->lifecycle_observer.joined != nullptr)
            entry->lifecycle_observer.joined(object, entry->lifecycle_observer.user);
        if (entry->lifecycle.joined != nullptr)
            entry->lifecycle.joined(object, entry->lifecycle.user);
        entry->owner->clear_sprites(*entry);
        auto* owner = entry->owner;
        // Only the actual join of the native caller proves an abandoned
        // C-fenced command frame cannot resume. Joining its target alone says
        // nothing about an external/manual caller still using the record.
        for (auto* dependent = owner->objects; dependent != nullptr;) {
            auto* next = dependent->next;
            if (dependent->dispatching && dependent->dispatch_owner == entry) {
                // The caller has joined, not merely its target. The abandoned
                // callback cannot resume: remove only its consumed prefix.
                // Its parked depth is not this retirement observer's depth.
                owner->close_dispatch(*dependent,0);
                if (dependent != entry && dependent->retired && !owner->destroying)
                    owner->unlink(dependent);
            }
            dependent = next;
        }
        if (entry->dispatching) {
            isle_game_commands_release(&owner->commands,&entry->commands);
        } else {
            owner->unlink(entry);
        }
    }
    void unlink(ObjectRecord* entry) noexcept {
        // A source owner is the semantic slot authority, including after native
        // join. Only its outside-OM release may recycle this registration.
        if (entry->source_registered) return;
        auto** at = &objects;
        while (*at != nullptr && *at != entry) at = &(*at)->next;
        if (*at != nullptr) *at = entry->next;
        at = &draws;
        while (*at != nullptr && *at != entry) at = &(*at)->draw_next;
        if (*at != nullptr) *at = entry->draw_next;
        isle_game_commands_release(&commands, &entry->commands);
        clear_sprites(*entry);
        recycle_object_record(entry);
    }
    void unlink_draw(ObjectRecord* entry) noexcept {
        auto** at = &draws;
        while (*at != nullptr && *at != entry) at = &(*at)->draw_next;
        if (*at != nullptr) *at = entry->draw_next;
        entry->draw_next = nullptr;
    }
    void link_draw(ObjectRecord* entry, RenderMetadata render, bool head = false) noexcept {
        unlink_draw(entry);
        entry->render = render;
        entry->drawing = true;
        auto** at = &draws;
        while (*at != nullptr && ((*at)->render.link < render.link ||
            ((*at)->render.link == render.link && ((*at)->render.priority > render.priority ||
             (!head && (*at)->render.priority == render.priority))))) at = &(*at)->draw_next;
        entry->draw_next = *at;
        *at = entry;
    }
    static Impl* sound_owner(IsleSoundRampSource* source) noexcept {
        if (!source || !source->owner) return nullptr;
        auto* self = static_cast<Impl*>(source->owner);
        return &self->sound == source && self->s.game == source->game &&
            self->sound_bindings.data() == source->bindings &&
            self->sound_bindings.size() == source->binding_capacity ? self : nullptr;
    }
    static IsleGameResult sound_publish(IsleSoundRampSource* source, IsleSoundRampBinding* binding) noexcept {
        auto* self = sound_owner(source);
        if (!self || !binding || binding->source != source || binding->object ||
            !binding->field || *binding->field) return ISLE_GAME_INVALID_STATE;
        auto* object = self->s.object(14, 0, 0x80000000u);
        if (!object) return ISLE_GAME_EXHAUSTED;
        if (!self->s.source_owner_register(object, {&binding->field, 1})) {
            const auto erased = self->s.erase(object);
            if (erased != ISLE_GAME_OK) return erased;
            return self->find(object) ? ISLE_GAME_EXECUTION_FAILURE : ISLE_GAME_INVALID_STATE;
        }
        binding->object = object;
        const auto& row = (binding->kind == ISLE_SOUND_RAMP_PAN ? source->D_800BEFD8 : source->D_800BEF60)[binding->index];
        binding->sound_request_serial = self->s.audio.sound_request_serial(static_cast<unsigned>(row.unk_04));
        const auto result = isle_game_object_set_source_update(source->game, object, nullptr);
        self->s.check(result, "Original sound updater removal");
        return result;
    }
    static IsleGameResult sound_reconcile(IsleSoundRampSource* source, IsleSoundRampBinding* binding,
        IsleGameObject* previous) noexcept {
        auto* self = sound_owner(source);
        if (!self || !binding || binding->source != source || !binding->object || !binding->field)
            return ISLE_GAME_INVALID_STATE;
        return self->s.source_reference_reconcile(binding->object, binding->field, previous) ?
            ISLE_GAME_OK : ISLE_GAME_INVALID_STATE;
    }
    static IsleGameResult sound_erase(IsleSoundRampSource* source, IsleSoundRampBinding* binding) noexcept {
        auto* self = sound_owner(source);
        if (!self || !binding || binding->source != source || !binding->object)
            return ISLE_GAME_INVALID_STATE;
        if (self->s.source_owner_joined(binding->object)) return ISLE_GAME_OK;
        return self->s.erase(binding->object);
    }
    static int sound_joined(IsleSoundRampSource* source, const IsleSoundRampBinding* binding) noexcept {
        auto* self = sound_owner(source);
        return self && binding && binding->source == source && binding->object &&
            self->s.source_owner_joined(binding->object);
    }
    static IsleGameResult sound_release(IsleSoundRampSource* source, IsleSoundRampBinding* binding) noexcept {
        auto* self = sound_owner(source);
        if (!self || !binding || binding->source != source || !binding->object ||
            !self->s.source_owner_collectable(binding->object)) return ISLE_GAME_INVALID_STATE;
        return self->s.source_owner_release(binding->object) ? ISLE_GAME_OK : ISLE_GAME_INVALID_STATE;
    }
    static IsleGameResult sound_write(IsleSoundRampSource* source, const IsleSoundRampBinding* binding,
        int32_t slot, uint32_t value) noexcept {
        auto* self = sound_owner(source);
        if (!self || self->s.failed() || !binding || binding->source != source) return ISLE_GAME_INVALID_STATE;
        const auto handle = static_cast<unsigned>(slot);
        auto& audio = self->s.audio;
        if (handle < game_audio::sound_slots &&
            (!binding->sound_request_serial || audio.sound_request_serial(handle) != binding->sound_request_serial))
            return ISLE_GAME_OK;
        const bool pan = binding->kind == ISLE_SOUND_RAMP_PAN;
        const auto result = pan ? audio.sound_pan(handle, value) : audio.sound_volume(handle, value);
        self->s.check(result, pan ? "Original sound pan" : "Original sound volume");
        return result == audio::Error::none ? ISLE_GAME_OK : ISLE_GAME_EXECUTION_FAILURE;
    }
};
::isle::menu::model::CameraBasisState& Services::camera_basis() noexcept { return impl_->camera_basis; }

Services::Services(IsleGame* owner, isle_arena& arena, ResourceView resources,
    game_input::Service& controls, game_audio::Session& sounds, ::isle::game::State& persistent)
    : game(owner), state(persistent), input(controls), audio(sounds), save(require_save(persistent)),
      rng(persistent.rng), controller(persistent.controller), start_flags(persistent.title_start_flags),
      impl_(std::make_unique<Impl>(*this, arena, resources)) {
    impl_->initialize();
}
IsleGameResult Services::reserve_native_capacity(std::size_t command_nodes,
    std::span<const IsleGameModelCapacity> models) noexcept {
    if (failed() || impl_->prepared_objects) return ISLE_GAME_INVALID_STATE;
    return isle_menu_reserve_native_capacity(game,&impl_->commands,command_nodes,
        models.data(),models.size());
}
Services::ObjectPreparation::~ObjectPreparation() {
    if (owner_ || record_) std::terminate();
}
bool Services::retire_objects() noexcept {
    if (impl_->prepared_objects || isle_game_require_idle(game) != ISLE_GAME_OK)
        return false;
    // Keep cross-object dispatch records until every native caller really
    // joins. Retiring a target cannot certify an external/manual caller.
    impl_->destroying = true;
    for (auto* entry = impl_->objects; entry != nullptr;) {
        auto* next = entry->next;
        if (!entry->retired) erase(entry->object);
        entry = next;
    }
    for (const auto* entry = impl_->objects; entry != nullptr; entry = entry->next)
        if (!entry->retired || entry->dispatching) return false;
    return true;
}
Services::~Services() {
    if (!retire_objects()) std::terminate();
    if (impl_->sound.game && (isle_sound_ramp_source_collect(&impl_->sound) != ISLE_GAME_OK ||
        isle_sound_ramp_source_close(&impl_->sound) != ISLE_GAME_OK)) std::terminate();
    while (impl_->objects != nullptr) {
        auto* entry = impl_->objects;
        // Neither failed joins nor still-pending external/manual calls permit
        // releasing callback storage. No synthetic completion or retry.
        if (!entry->retired || entry->dispatching)
            std::terminate();
        entry->commands.processing = 0;
        if (entry->source_registered) {
            if (!source_owner_release(entry->object)) std::terminate();
        } else impl_->unlink(entry);
    }
}
IsleGameResult Services::tick() noexcept {
    const auto updated = isle_game_tick(game);
    // Stop-update is a normal terminal boundary; an actual traversal failure
    // must retain the engine's first diagnostic before collection can replace it.
    if (updated != ISLE_GAME_OK && updated != ISLE_GAME_STOPPED)
        fail(isle_game_error(game));
    auto* sound = isle_sound_ramp_source_current(game);
    const auto collected = sound ? isle_sound_ramp_source_collect(sound) : ISLE_GAME_OK;
    check(collected, "Original sound joined-incarnation collection");
    return updated == ISLE_GAME_OK ? collected : updated;
}
bool Services::failed() const noexcept { return impl_->error[0] != '\0'; }
const char* Services::error() const noexcept { return impl_->error; }
void Services::fail(const char* text) noexcept {
    if (impl_->error[0] != '\0') return;
    if (text == nullptr || *text == '\0') text = "menu scene service failure";
    std::size_t i = 0;
    while (i + 1 < sizeof(impl_->error) && text[i] != '\0') { impl_->error[i] = text[i]; ++i; }
    impl_->error[i] = '\0';
}
bool Services::check(IsleGameResult result, const char* operation) noexcept {
    if (result != ISLE_GAME_OK) fail(operation);
    return result == ISLE_GAME_OK && !failed();
}
bool Services::check(::isle::audio::Error result, const char* operation) noexcept {
    if (result != ::isle::audio::Error::none) fail(operation);
    return result == ::isle::audio::Error::none && !failed();
}
bool Services::wait(std::uint32_t updates) noexcept {
    if (failed()) return false;
    return check(isle_game_wait(game, updates), "menu native process wait");
}
IsleGameObject* Services::object(std::uint32_t id, std::uint8_t link, std::uint32_t priority) noexcept {
    if (failed() || impl_->destroying) return nullptr;
    Impl::ObjectRecord* record = nullptr;
    if (!check(impl_->take_object_record(record),"menu native bookkeeping arena exhausted")) return nullptr;
    impl_->initialize_object_record(*record);
    if (!check(isle_game_add_object(game, id, link, priority, Impl::default_update, record,
            &record->object), "menu native object creation")) {
        impl_->recycle_object_record(record);
        return nullptr;
    }
    if (impl_->publish_object_record(*record) != ISLE_GAME_OK) {
        erase(record->object);
        return nullptr;
    }
    return record->object;
}
IsleGameResult Services::prepare_object(ObjectPreparation& preparation) noexcept {
    if (preparation.owner_ || preparation.record_) return ISLE_GAME_INVALID_STATE;
    if (failed() || impl_->destroying) return ISLE_GAME_INVALID_STATE;
    Impl::ObjectRecord* record = nullptr;
    const auto result = impl_->take_object_record(record);
    if (result != ISLE_GAME_OK) return result;
    preparation.owner_ = this;
    preparation.record_ = record;
    ++impl_->prepared_objects;
    return ISLE_GAME_OK;
}
IsleGameResult Services::publish_object(ObjectPreparation& preparation, ::IsleSourceFactoryResources& resources,
    std::uint32_t id, std::uint8_t link, std::uint32_t priority, IsleGameObject** output) noexcept {
    if (output) *output = nullptr;
    if (!output) return ISLE_GAME_INVALID_ARGUMENT;
    if (preparation.owner_ != this) return ISLE_GAME_WRONG_OWNER;
    if (!preparation.record_ || failed()) return ISLE_GAME_INVALID_STATE;
    auto* record = static_cast<Impl::ObjectRecord*>(preparation.record_);
    impl_->initialize_object_record(*record);
    const auto result = isle_source_factory_publish_object(&resources,id,link,priority,
        Impl::default_update,record,&record->object);
    if (!check(result,"scene prepared native object publication")) return result;
    // Native publication transferred real ownership. A later invariant failure
    // retains this registered record for ordinary retirement, never cancellation.
    preparation.record_ = nullptr;
    preparation.owner_ = nullptr;
    --impl_->prepared_objects;
    *output = record->object;
    const auto callbacks = impl_->publish_object_record(*record);
    if (callbacks != ISLE_GAME_OK) return callbacks;
    return ISLE_GAME_OK;
}
IsleGameResult Services::cancel_object(ObjectPreparation& preparation) noexcept {
    if (!preparation.owner_ && !preparation.record_) return ISLE_GAME_INVALID_STATE;
    if (preparation.owner_ != this) return ISLE_GAME_WRONG_OWNER;
    if (!preparation.record_) return ISLE_GAME_INVALID_STATE;
    impl_->recycle_object_record(static_cast<Impl::ObjectRecord*>(preparation.record_));
    preparation.record_ = nullptr;
    preparation.owner_ = nullptr;
    --impl_->prepared_objects;
    return ISLE_GAME_OK;
}
bool Services::set_update(IsleGameObject* object, IsleGameCallback callback, void* user) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || record->deleting) { fail("scene update owner is unregistered or retiring"); return false; }
    if (record->native_commands) { fail("native source update ownership cannot be replaced by a legacy callback"); return false; }
    return check(isle_menu_set_update(game, record->object, callback, user), "scene source update replacement");
}
bool Services::set_lifecycle(IsleGameObject* object, ObjectLifecycle lifecycle) noexcept {
    auto* record = impl_->lifecycle_record(object);
    if (record == nullptr) return false;
    // Failed scenes still must release borrowed observer userdata. Permit only
    // a validated detach; never install new work or clear the sticky failure.
    const bool detach = !lifecycle.retiring && !lifecycle.joined && !lifecycle.user;
    if (failed() && !detach) return false;
    record->lifecycle = lifecycle;
    return true;
}
bool Services::observe_lifecycle(IsleGameObject* object, ObjectLifecycle observer) noexcept {
    if (object == nullptr) {
        fail("scene lifecycle observer requires an explicit owner");
        return false;
    }
    auto* record = impl_->lifecycle_record(object);
    if (record == nullptr || failed()) return false;
    if (observer.user == nullptr || (!observer.retiring && !observer.joined) ||
        record->lifecycle_observer.user != nullptr) {
        fail("scene lifecycle observer requires an unused slot and callback identity");
        return false;
    }
    record->lifecycle_observer = observer;
    return true;
}
bool Services::unobserve_lifecycle(IsleGameObject* object, void* user) noexcept {
    if (object == nullptr) {
        fail("scene lifecycle observer detach requires an explicit owner");
        return false;
    }
    auto* record = impl_->lifecycle_record(object);
    if (record == nullptr) return false;
    if (user == nullptr || record->lifecycle_observer.user != user) {
        fail("scene lifecycle observer detach requires its registered identity");
        return false;
    }
    record->lifecycle_observer = {};
    return true;
}
bool Services::set_command_handler(IsleGameObject* object, IsleGameCommandHandler callback, void* user) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || record->deleting) { fail("scene command owner is unregistered or retiring"); return false; }
    if (record->native_commands) { fail("native source commands require their C update boundary"); return false; }
    record->handler = callback;
    record->handler_user = user;
    return !failed();
}
bool Services::set_command_queued_observer(IsleGameObject* object, IsleGameCommandHandler callback, void* user) noexcept {
    auto* record=impl_->find(object);
    if (!record || record->deleting) { fail("scene command borrow owner is unregistered or retiring"); return false; }
    record->command_queued=callback; record->command_queued_user=user;
    return !failed();
}
bool Services::source_owner_register(IsleGameObject* object,
    std::span<IsleGameObject** const> fields) noexcept {
    auto* record = object ? impl_->find(object) : nullptr;
    if (failed()) return false;
    if (!record || record->deleting || record->source_registered) {
        fail("scene source registration requires a unique live Services owner");
        return false;
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (!fields[i] || *fields[i]) {
            fail("scene source registration requires actual NULL canonical fields");
            return false;
        }
        for (std::size_t j = 0; j < i; ++j) if (fields[i] == fields[j]) {
            fail("scene source registration repeats a canonical field");
            return false;
        }
    }
    if (!check(isle_game_object_retain_identity(game, object), "scene source native identity retain")) return false;
    record->source_fields = fields;
    record->source_registered = true;
    return true;
}
bool Services::source_reference_assign(IsleGameObject* receiver, IsleGameObject** field,
    IsleGameObject* source) noexcept {
    auto* record = receiver ? impl_->find(receiver) : nullptr;
    if (!record || !record->source_registered || record->deleting ||
        std::find(record->source_fields.begin(), record->source_fields.end(), field) == record->source_fields.end()) {
        fail("scene reference assignment requires an actual live registered canonical field");
        return false;
    }
    auto* sender = source ? impl_->find(source) : nullptr;
    if (source && (!sender || !sender->source_registered)) {
        fail("scene reference assignment source is not registered");
        return false;
    }
    if (*field == source) return true;
    auto* old = *field ? impl_->find(*field) : nullptr;
    if (*field && (!old || !old->source_registered || !old->source_borrows.fields)) {
        fail("scene reference assignment found an unowned canonical field");
        return false;
    }
    if (sender) ++sender->source_borrows.fields;
    *field = source;
    if (old) --old->source_borrows.fields;
    return true;
}
bool Services::source_reference_reconcile(IsleGameObject* receiver, IsleGameObject** field,
    IsleGameObject* previous) noexcept {
    auto* record = receiver ? impl_->find(receiver) : nullptr;
    if (!record || !record->source_registered ||
        std::find(record->source_fields.begin(), record->source_fields.end(), field) == record->source_fields.end() ||
        (record->deleting && (record->retired || *field || isle_menu_current_object(game) != receiver))) {
        fail("scene reference reconciliation requires a registered field or its current deleting owner's clear");
        return false;
    }
    if (*field == previous) return true;
    auto* sender = *field ? impl_->find(*field) : nullptr;
    if (*field && (!sender || !sender->source_registered)) {
        fail("scene reference reconciliation source is not registered");
        return false;
    }
    auto* old = previous ? impl_->find(previous) : nullptr;
    if (previous && (!old || !old->source_registered || !old->source_borrows.fields)) {
        fail("scene reference reconciliation found an unowned previous field");
        return false;
    }
    if (sender) ++sender->source_borrows.fields;
    if (old) --old->source_borrows.fields;
    return true;
}
SourceBorrows Services::source_owner_borrows(IsleGameObject* object) const noexcept {
    const auto* record = object ? impl_->find(object) : nullptr;
    return record && record->source_registered ? record->source_borrows : SourceBorrows{};
}
bool Services::source_owner_collectable(IsleGameObject* object) const noexcept {
    const auto* record = object ? impl_->find(object) : nullptr;
    return record && record->source_registered && record->retired && !record->dispatching &&
        !record->source_borrows.queued && !record->source_borrows.fields;
}
bool Services::source_owner_release(IsleGameObject* object) noexcept {
    if (!source_owner_collectable(object)) return false;
    auto* record = impl_->find(object);
    // Native release enforces actual outside-OM/callback exclusion as well.
    if (isle_game_object_release_identity(game, object) != ISLE_GAME_OK) return false;
    record->source_registered = false;
    record->source_fields = {};
    impl_->unlink(record);
    return true;
}
bool Services::source_owner_registered(IsleGameObject* object) const noexcept {
    const auto* record = object ? impl_->find(object) : nullptr;
    return record && record->source_registered;
}
bool Services::source_owner_joined(IsleGameObject* object) const noexcept {
    const auto* record = object ? impl_->find(object) : nullptr;
    return record && record->source_registered && record->retired;
}
bool Services::source_commands_native(IsleGameObject* object) noexcept {
    auto* record = object ? impl_->find(object) : nullptr;
    if (failed() || !record || record->deleting || !record->source_registered ||
        record->dispatching || record->commands.processing || record->handler) {
        fail("native source commands require an idle registered owner without a legacy handler");
        return false;
    }
    record->native_commands = true;
    return true;
}
bool Services::source_commands_begin(IsleGameObject* object, IsleSourceCommandScope& scope) noexcept {
    scope = {};
    auto* record = object ? impl_->find(object) : nullptr;
    if (failed() || !record || record->deleting || !record->source_registered ||
        !record->native_commands || record->dispatching || record->commands.processing) {
        fail("native source command scope requires its idle live registered owner");
        return false;
    }
    if (!check(isle_menu_command_fault_begin(game,object,Impl::owned_command_fault,record),
            "native source command scope is not a real synchronous object update")) return false;
    record->dispatching = true;
    record->dispatch_owner = record;
    scope = {&impl_->commands,&record->commands,record};
    return true;
}
bool Services::source_commands_end(IsleSourceCommandScope& scope, IsleGameResult result,
    int delete_requested) noexcept {
    Impl::ObjectRecord* record = nullptr;
    for (auto* entry = impl_->objects; entry; entry = entry->next)
        if (entry == scope.context) { record = entry; break; }
    if (!record || scope.pool != &impl_->commands || scope.queue != &record->commands ||
        !record->native_commands || !record->dispatching) {
        fail("native source command completion has no matching owned scope");
        return false;
    }
    const auto disarmed = isle_menu_command_fault_end(game,record);
    scope = {};
    if (result != ISLE_GAME_OK || disarmed != ISLE_GAME_OK || failed()) {
        impl_->close_dispatch(*record,1);
        if (result != ISLE_GAME_OK) fail("native source command admission or execution failed");
        if (disarmed != ISLE_GAME_OK) fail("native source command fault scope completion failed");
        return false;
    }
    record->dispatching = false;
    record->dispatch_owner = nullptr;
    if (record->retired) impl_->unlink(record);
    else if (delete_requested) erase(record->object);
    return !failed();
}
bool Services::source_command_before_transfer(IsleGameObject* object) noexcept {
    auto* record = object ? impl_->find(object) : nullptr;
    if (!record || !record->dispatching || !record->commands.processing || !record->commands.custom_callback_open) {
        fail("scene source transfer requires the active custom command handler");
        return false;
    }
    isle_game_command_finish(&record->commands);
    return true;
}
bool Services::process_commands(IsleGameObject* object) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr) { fail("scene command processing owner is unregistered"); return false; }
    if (record->native_commands) { fail("native source commands require their C update boundary"); return false; }
    if (record->deleting) return !failed();
    if (record->dispatching) { fail("recursive scene command dispatch"); return false; }
    int erase_requested = 0;
    record->dispatching = true;
    auto* dispatch_owner = impl_->find(isle_menu_current_object(game));
    // A retained retired record may share an unregistered caller's reused
    // native address. Only a current registration can certify that caller's join.
    record->dispatch_owner = dispatch_owner != nullptr && !dispatch_owner->retired ? dispatch_owner : nullptr;
    const auto status = isle_game_commands(game, record->object, &impl_->commands, &record->commands,
                                           record->handler, record->handler_user, &erase_requested);
    record->dispatching = false;
    record->dispatch_owner = nullptr;
    if (record->retired) impl_->unlink(record);
    else if (erase_requested) erase(record->object);
    return check(status, "scene source command processing");
}
bool Services::send_command(IsleGameObject* object, std::int32_t command, IsleGameObject* source) noexcept {
    if (failed()) return false;
    auto* record = impl_->find(object);
    if (record == nullptr || record->deleting) { fail("scene command destination is unregistered or retiring"); return false; }
    if (source == nullptr) source = isle_menu_current_object(game);
    // Source fields may outlive delivery. An unregistered sender has neither a
    // semantic slot nor a native identity hold and could alias a later owner.
    // Built-ins never consume sender identity; ordinary menu queues stay opt-in.
    if (record->source_registered && (command >= 0 || command < -5) && source) {
        const auto* sender = impl_->find(source);
        if (!sender || !sender->source_registered) {
            fail("scene source command sender is not registered");
            return false;
        }
    }
    if (!check(isle_game_command_send(&impl_->commands, &record->commands, command, source), "scene command enqueue")) return false;
    if (record->command_queued &&
        !check(isle_menu_observe_command_queued(game, record->object, command, source,
            record->command_queued, record->command_queued_user), "scene command enqueue observer"))
        return false;
    return !failed();
}
bool Services::send_command_to_link(std::uint8_t link, std::int32_t command, IsleGameObject* source) noexcept {
    if (link >= 32) { fail("scene command update link is invalid"); return false; }
    for (auto* object = isle_menu_first_object(game, link); object != nullptr; object = isle_menu_next_object(game, object)) {
        auto* record = impl_->find(object);
        if (record != nullptr && !record->deleting && !send_command(object, command, source)) return false;
    }
    return !failed();
}
bool Services::set_render(IsleGameObject* object, RenderMetadata render) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || record->deleting || render.link >= 32) { fail("scene render metadata owner/link is invalid"); return false; }
    impl_->link_draw(record, render);
    return !failed();
}
bool Services::render_metadata(IsleGameObject* object, RenderMetadata& output) const noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || !record->drawing || record->deleting) return false;
    output = record->render;
    return true;
}
bool Services::render_order(std::uint8_t link, std::span<RenderOrderEntry> output,
                            std::size_t& written) const noexcept {
    written = 0;
    if (link >= 32) return false;
    std::size_t count = 0;
    for (auto* owner = impl_->draws; owner != nullptr; owner = owner->draw_next)
        if (owner->drawing && !owner->deleting && owner->render.link == link) ++count;
    if (output.size() < count) return false;
    for (auto* owner = impl_->draws; owner != nullptr; owner = owner->draw_next)
        if (owner->drawing && !owner->deleting && owner->render.link == link)
            output[written++] = {owner->object,owner->render};
    return true;
}
bool Services::move_to_head(IsleGameObject* object) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || !record->drawing || record->deleting) { fail("scene DL head owner is invalid"); return false; }
    impl_->link_draw(record, record->render, true);
    return !failed();
}
bool Services::move_to_tail(IsleGameObject* object) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr || !record->drawing || record->deleting) { fail("scene DL tail owner is invalid"); return false; }
    impl_->link_draw(record, record->render);
    return !failed();
}
IsleGameProcess* Services::process(IsleGameObject* object, IsleGameCallback entry, void* user,
    IsleGameProcessKind kind, std::uint32_t priority) noexcept {
    IsleGameProcess* result = nullptr;
    if (failed() || impl_->destroying) return nullptr;
    if (!check(isle_game_add_process(game, object, entry, user, kind, priority, &result), "menu native process creation")) return nullptr;
    return result;
}
void Services::end_process(IsleGameProcess* process) noexcept {
    check(isle_game_end_process(game, process), "menu native process end");
}
void Services::end_processes(IsleGameObject* object) noexcept {
    check(isle_menu_end_processes(game, object), "menu native object process end");
}
IsleGameResult Services::erase(IsleGameObject* object) noexcept {
    auto* record = impl_->find(object);
    if (record == nullptr) { fail("menu erasing an unregistered native object"); return ISLE_GAME_INVALID_ARGUMENT; }
    object = record->object;
    if (record->deleting && isle_menu_current_object(game) == object) return ISLE_GAME_OK;
    const auto prior_fault = isle_game_status(game);
    record->deleting = true;
    const auto result = isle_game_delete_object(game, object);
    // Native deletion retains the Game fault after accepting retirement. Do not
    // turn that earlier fault into a new Services failure: real observers, not
    // the requested-deletion flag, prove admission or joined record removal.
    const auto* remaining = impl_->find(object);
    if (prior_fault == ISLE_GAME_OK || result != prior_fault ||
        (remaining && !remaining->native_retiring))
        check(result, "scene native whole-object deletion");
    return result;
}
SpriteHandle Services::sprite(std::uint32_t identity, std::uint8_t link, std::uint32_t priority,
                              std::uint32_t object_id) noexcept {
    if (link >= 32) { fail("invalid menu sprite render link"); return {}; }
    auto* owner = object(object_id);
    if (owner == nullptr) return {};
    auto* child = append_sprite(owner, identity);
    if (child == nullptr) { erase(owner); return {}; }
    impl_->link_draw(impl_->find(owner), {link,priority,0xffffffffu});
    return {owner, child};
}
IsleGameSprite* Services::append_empty_sprite(IsleGameObject* object) noexcept {
    if (failed()) return nullptr;
    auto* owner = impl_->lifecycle_record(object);
    if (owner == nullptr) return nullptr;
    IsleSprite empty{};
    empty.attr = ISLE_SP_HIDDEN;
    auto* record = impl_->attach_sprite(*owner, nullptr, nullptr,
        sprite::RasterBinding::no_index, empty, 0);
    return record ? record->sprite : nullptr;
}
IsleGameSprite* Services::sprite_from_view(const IsleSprite* expected) noexcept {
    if (expected == nullptr || failed()) return nullptr;
    for (auto* owner = impl_->objects; owner != nullptr; owner = owner->next) {
        if (owner->deleting || owner->retired) continue;
        for (auto* record = owner->sprites; record != nullptr; record = record->next) {
            const auto* current = view(record->sprite);
            if (current == nullptr) return nullptr;
            if (current == expected) return record->sprite;
        }
    }
    return nullptr;
}
IsleGameSprite* Services::append_sprite(IsleGameObject* object, std::uint32_t identity) noexcept {
    if (failed()) return nullptr;
    std::size_t index = 0;
    const auto* initial = impl_->resource_initial(identity, index);
    return initial ? append_sprite(object,index,*initial) : nullptr;
}
IsleGameSprite* Services::append_sprite(IsleGameObject* object, std::size_t index,
                                      const IsleSprite& initial, std::uint64_t generation) noexcept {
    if (failed()) return nullptr;
    auto* owner = impl_->find(object);
    if (owner == nullptr || owner->deleting || owner->retired) {
        fail("scene sprite owner is unregistered or retiring"); return nullptr;
    }
    auto* record = impl_->attach_sprite(*owner,nullptr,nullptr,index,initial,generation);
    return record ? record->sprite : nullptr;
}
IsleGameSprite* Services::add_sprite_sibling(IsleGameSprite* existing, std::uint32_t identity) noexcept {
    if (failed()) return nullptr;
    std::size_t index = 0;
    const auto* initial = impl_->resource_initial(identity,index);
    return initial ? add_sprite_sibling(existing,index,*initial) : nullptr;
}
IsleGameSprite* Services::add_sprite_sibling(IsleGameSprite* existing, std::size_t index,
    const IsleSprite& initial, std::uint64_t generation) noexcept {
    if (failed()) return nullptr;
    auto* previous = impl_->find_sprite(existing);
    if (previous == nullptr) { fail("scene sprite sibling is unregistered or retiring"); return nullptr; }
    auto* record = impl_->attach_sprite(*previous->owner,previous->parent,previous,index,initial,generation);
    return record ? record->sprite : nullptr;
}
IsleGameSprite* Services::append_sprite_child(IsleGameSprite* parent, std::uint32_t identity) noexcept {
    if (failed()) return nullptr;
    std::size_t index = 0;
    const auto* initial = impl_->resource_initial(identity,index);
    return initial ? append_sprite_child(parent,index,*initial) : nullptr;
}
IsleGameSprite* Services::append_sprite_child(IsleGameSprite* parent, std::size_t index,
    const IsleSprite& initial, std::uint64_t generation) noexcept {
    if (failed()) return nullptr;
    auto* ancestor = impl_->find_sprite(parent);
    if (ancestor == nullptr) { fail("scene sprite parent is unregistered or retiring"); return nullptr; }
    auto* record = impl_->attach_sprite(*ancestor->owner,ancestor,nullptr,index,initial,generation);
    return record ? record->sprite : nullptr;
}
bool Services::rebind_sprite(IsleGameSprite* sprite, std::uint32_t identity) noexcept {
    const auto resources = impl_->resources.sprites;
    for (std::size_t i = 0; i < resources.size(); ++i) {
        if (resources[i].identity != identity) continue;
        const auto* replacement = resources[i].sprite.view();
        if (replacement == nullptr) { fail("scene replacement resource is uninitialized"); return false; }
        return replace_sprite(sprite, i, *replacement);
    }
    fail("scene replacement sprite identity is unknown");
    return false;
}
bool Services::replace_sprite(IsleGameSprite* sprite, std::size_t resource, const IsleSprite& replacement,
                              std::uint64_t generation) noexcept {
    if (failed()) return false;
    auto* record = impl_->find_sprite(sprite);
    if (record == nullptr) { fail("scene replacement sprite is unregistered"); return false; }
    auto* destination = view(sprite);
    if (destination == nullptr) return false;
    *destination = replacement;
    record->resource = resource;
    record->generation = generation;
    return true;
}
bool Services::restore_sprite_after_failure(IsleGameSprite* sprite, std::size_t resource,
                                           const IsleSprite& replacement, std::uint64_t generation) noexcept {
    IsleGameCounts counts{};
    if (!failed() || isle_game_counts(game,&counts) != ISLE_GAME_OK || counts.processes)
        return false;
    auto* record = impl_->find_sprite(sprite);
    if (!record) return false;
    // The ordinary view() goes through check(), which deliberately rejects a
    // sticky Services failure. This joined-only teardown retains that failure.
    IsleSprite* destination=nullptr;
    if (isle_game_sprite_view(game,sprite,&destination) != ISLE_GAME_OK || !destination)
        return false;
    *destination = replacement;
    record->resource = resource;
    record->generation = generation;
    return true;
}
bool Services::remove_sprites(IsleGameObject* object) noexcept {
    auto* owner = impl_->find(object);
    if (owner == nullptr || owner->deleting || owner->retired) {
        fail("menu sprite removal owner is unregistered or retiring"); return false;
    }
    if (impl_->lifecycle_record(owner->object) == nullptr) return false;
    for (auto* record = owner->sprites; record != nullptr; record = record->next)
        if (view(record->sprite) == nullptr) return false;
    for (auto* record = owner->sprites; record != nullptr; record = record->next)
        if (!check(isle_game_remove_sprite(game, record->sprite), "menu native sprite removal")) return false;
    impl_->clear_sprites(*owner);
    return !failed();
}
IsleSprite* Services::view(IsleGameSprite* sprite) noexcept {
    IsleSprite* result = nullptr;
    if (!check(isle_game_sprite_view(game, sprite, &result), "menu sprite mutable view")) return nullptr;
    return result;
}
bool Services::sprite_links(IsleGameSprite* sprite, SpriteHandle& owner,
    IsleGameSprite*& parent, IsleGameSprite*& child, IsleGameSprite*& next,
    IsleGameSprite*& previous) noexcept {
    owner={};parent=child=next=previous=nullptr;
    auto* record=impl_->find_sprite(sprite);
    if (!record) return false;
    owner={record->owner->object,record->sprite};
    parent=record->parent?record->parent->sprite:nullptr;
    child=record->child?record->child->sprite:nullptr;
    next=record->sibling?record->sibling->sprite:nullptr;
    auto* first=record->parent?record->parent->child:record->owner->roots;
    for (auto* p=first;p && p!=record;p=p->sibling) previous=p->sprite;
    return true;
}
bool Services::clear_sprite_link(IsleGameSprite* sprite,bool parent) noexcept {
    if (failed()) return false;
    auto* record=impl_->find_sprite(sprite);
    if (!record || !view(sprite)) return false;
    if (parent) {
        if (record->parent) return false;
        record->parent=nullptr;
    } else {
        if (record->child) return false;
        record->child=nullptr;
    }
    return true;
}
bool Services::clear_sprite_root_links(IsleGameSprite* sprite) noexcept {
    if (failed()) return false;
    auto* record=impl_->find_sprite(sprite);
    if (!record || record->parent) {
        fail("scene root-link clear requires an actual live root sprite"); return false;
    }
    bool root=false;
    for (auto* p=record->owner->roots;p;p=p->sibling) if (p==record) root=true;
    if (!root || !view(sprite)) {
        fail("scene root-link clear rejects an orphaned attachment"); return false;
    }
    if (!check(isle_game_sprite_clear_display_cache(game,sprite),
        "scene root sprite native cache clear")) return false;
    record->child=record->child_tail=nullptr;
    record->parent=nullptr;
    return true;
}
bool Services::sprite_root(IsleGameObject* object, IsleGameSprite*& root) noexcept {
    root=nullptr;
    auto* record=impl_->find(object);
    if (!record || record->deleting || record->retired) return false;
    root=record->roots?record->roots->sprite:nullptr;
    return true;
}
std::size_t Services::sprite_count() const noexcept {
    std::size_t result = 0;
    for (auto* owner = impl_->draws; owner != nullptr; owner = owner->draw_next) {
        if (owner->deleting || isle_menu_object_hidden(game, owner->object)) continue;
        for (auto* sprite = owner->sprites; sprite != nullptr; sprite = sprite->next) ++result;
    }
    return result;
}
bool Services::sprite_draws(std::span<::isle::sprite::Draw> output, std::size_t& written) noexcept {
    written = 0;
    if (!impl_->prepare_sprites(output.size())) return false;
    for (auto* owner = impl_->draws; owner != nullptr; owner = owner->draw_next) {
        if (owner->deleting || isle_menu_object_hidden(game, owner->object)) continue;
        for (auto* record = owner->roots; record != nullptr;) {
            const bool visible = !(record->prepared.attr & ISLE_SP_HIDDEN);
            if (visible) output[written++] = {record->resource, &record->prepared, record->generation};
            record = Impl::next_sprite(record,visible);
        }
    }
    return true;
}
bool Services::sprite_draws(std::span<SpriteDraw> output, std::size_t& written) noexcept {
    written = 0;
    if (!impl_->prepare_sprites(output.size())) return false;
    for (auto* owner = impl_->draws; owner != nullptr; owner = owner->draw_next) {
        if (owner->deleting || isle_menu_object_hidden(game, owner->object)) continue;
        for (auto* record = owner->roots; record != nullptr;) {
            const bool visible = !(record->prepared.attr & ISLE_SP_HIDDEN);
            if (visible) output[written++] = {
                {record->resource, &record->prepared, record->generation},owner->object,owner->render};
            record = Impl::next_sprite(record,visible);
        }
    }
    return true;
}
std::span<const SpriteResource> Services::sprite_resources() const noexcept { return impl_->resources.sprites; }
ResourceView Services::resources() const noexcept { return impl_->resources; }
bool Services::begin_fade(bool reveal, float seconds, std::array<std::uint8_t,3> rgb, bool delayed) noexcept {
    auto* source=screen_transition_source();
    if (failed()) return false;
    if (!std::isfinite(seconds) || seconds<=0 ||
        !std::isfinite(static_cast<float>(255.0/(static_cast<double>(seconds)*60.0)))) {
        fail("invalid source screen fade duration"); return false;
    }
    if (!source->D_800BE2C8 &&
        !check(isle_screen_transition_func_800A7F68(source,0,1),"source transition camera")) return false;
    if (!check(isle_screen_transition_func_800A7470(source,rgb[0],rgb[1],rgb[2]),"source transition color")) return false;
    return check(delayed ? isle_screen_transition_func_800A7918(source,reveal,seconds) :
        isle_screen_transition_func_800A7860(source,reveal,seconds),"source solid transition");
}
FadeView Services::fade() const noexcept {
    const auto& source=impl_->transition.source;
    return {impl_->transition.solid()!=nullptr,source.D_800AF050!=0,
        {static_cast<uint8_t>(source.D_800AF054),static_cast<uint8_t>(source.D_800AF058),
         static_cast<uint8_t>(source.D_800AF05C)},static_cast<uint8_t>(source.D_800AF060)};
}
IsleScreenTransitionSource* Services::screen_transition_source() noexcept { return &impl_->transition.source; }
::isle::screen_transition::Owner& Services::screen_transition() noexcept { return impl_->transition; }
int Services::play_sound(std::uint32_t sound, game_audio::Parameters parameters) noexcept {
    int slot = -1;
    if (!check(audio.play_sound(sound, parameters, slot), "menu play sound")) return -1;
    return slot;
}
IsleGameResult Services::ramp_sound_volume(int slot, std::uint32_t from, std::uint32_t to,
    std::int32_t updates, std::int32_t* source_result) noexcept {
    const auto result = isle_sound_ramp_start_volume(isle_sound_ramp_source_current(game), slot, from, to, updates, source_result);
    check(result, "Original volume ramp admission");
    return result;
}
IsleGameResult Services::ramp_sound_pan(int slot, std::uint32_t from, std::uint32_t to,
    std::int32_t updates, std::int32_t* source_result) noexcept {
    const auto result = isle_sound_ramp_start_pan(isle_sound_ramp_source_current(game), slot, from, to, updates, source_result);
    check(result, "Original pan ramp admission");
    return result;
}
IsleGameResult Services::reset_sound_ramps() noexcept {
    const auto result = isle_sound_ramp_source_reset(isle_sound_ramp_source_current(game));
    check(result, "Original sound calendar reset");
    return result;
}
IsleGameResult Services::stop_sound_ramps() noexcept {
    const auto result = isle_sound_ramp_source_stop(isle_sound_ramp_source_current(game));
    check(result, "Original sound ramp retirement");
    return result;
}
bool Services::fade_all_sounds(std::int32_t updates) noexcept {
    return check(isle_sound_ramp_fade_all(isle_sound_ramp_source_current(game), updates), "Original AB918 sound fade");
}
void Services::request_exit(std::int32_t result) noexcept {
    if (!impl_->exit) { impl_->exit = true; impl_->result = result; }
}
bool Services::exit_requested() const noexcept { return impl_->exit; }
std::int32_t Services::exit_result() const noexcept { return impl_->result; }
} // namespace isle::scene
