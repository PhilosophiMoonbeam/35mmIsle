#include "scene_services.hpp"
#include "actor_source.h"
#include "scene_storage.hpp"
#include "audio_fixture.hpp"
#include "engine_fixture.h"
#include "source_factory_resources.h"
#include "borrowed_model_kernel.hpp"
#include "sprite_producer.hpp"

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <thread>
#include <vector>

namespace a = isle::audio;
namespace f = isle::audio_test;
namespace g = isle::game_audio;
namespace sc = isle::scene;
namespace fs = std::filesystem;
namespace {
int failures = 0;
void check(bool condition, std::string_view meaning) {
    if (!condition) { ++failures; std::cerr << "FAIL: " << meaning << '\n'; }
}
// Authored CPU-only audio contract fixture. These tests never build/complete an
// RSP task or submit PCM; no device, readiness or audio execution is qualified.
struct AudioOwner {
    const std::uint32_t* words = nullptr;
    unsigned retired = 0, submits = 0, finishes = 0;
    static bool initialize(void* p, std::span<std::uint32_t> words) noexcept {
        static_cast<AudioOwner*>(p)->words = words.data();
        return words.size_bytes() == a::AudioService::rdram_bytes;
    }
    static bool ready(void* p, std::span<std::uint32_t> words) noexcept {
        return static_cast<AudioOwner*>(p)->words == words.data();
    }
    static void reset(void*) noexcept {} // There is no coprocessor in this CPU-only fixture.
    static void retire(void* p) noexcept {
        auto& self = *static_cast<AudioOwner*>(p); self.words = nullptr; ++self.retired;
    }
    static g::Output::Info inspect(void*) noexcept { return {g::Output::State::ready,g::source_rate}; }
    static g::Output::Acceptance submit(void* p, std::span<const std::int16_t>) noexcept {
        ++static_cast<AudioOwner*>(p)->submits;
        return {}; // Unexpected PCM submission is a fixture failure, not a Null sink.
    }
    static bool finish(void* p) noexcept { ++static_cast<AudioOwner*>(p)->finishes; return false; }
    static g::Output::State poll(void*) noexcept { return g::Output::State::failed; }
    g::CreateResult create() {
        f::Fixture fixture;
        auto bank = fixture.decode();
        auto bytes = std::make_shared<a::Bytes>(92);
        (*bytes)[0] = std::byte{'S'}; (*bytes)[1] = std::byte{'1'};
        f::put16(*bytes,2,1); f::put32(*bytes,4,12); f::put32(*bytes,8,80);
        f::put32(*bytes,12,68); f::put32(*bytes,76,48);
        constexpr std::array<unsigned,12> track{0,0xc0,0,0,0x90,60,127,48,48,0xff,0x2f,0};
        for (std::size_t i = 0; i < track.size(); ++i) (*bytes)[80+i] = std::byte(track[i]);
        auto sequences = a::hydrate_sequences(bytes);
        check(bool(bank) && bool(sequences),"authored audio fixture descriptors hydrate");
        g::Resources resources;
        resources.sounds = bank.asset; resources.music = bank.asset; resources.sequences = sequences.asset;
        resources.coefficients = f::coefficients(); resources.priorities = {100};
        const std::array sections{a::effects::Section{0,160,1000,-1000,2000}};
        return g::Session::create(std::move(resources),{a::effects::Routing::network,512,sections},
            {this,inspect,submit,finish,poll},{this,initialize,ready,reset,retire});
    }
};
struct Profile {
    fs::path path;
    explicit Profile(const fs::path& parent) {
        static unsigned sequence = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 100; ++i) {
            auto candidate = parent / ("35mmisle-scenes-"+std::to_string(stamp)+"-"+std::to_string(++sequence));
            if (fs::create_directory(candidate)) { path = std::move(candidate); return; }
        }
        throw std::runtime_error("cannot create owned scene service test profile");
    }
    ~Profile() { std::error_code error; fs::remove_all(path,error); }
};
struct Commands {
    sc::Services* services = nullptr;
    std::array<int,16> values{};
    unsigned count = 0;
    IsleGameObject* last_source = nullptr;
    IsleGameObject* replacement = nullptr;
};
void handler(IsleGameObject* object, std::int32_t command, IsleGameObject* source, void* opaque) {
    auto& state = *static_cast<Commands*>(opaque);
    state.values[state.count++] = command;
    state.last_source = source;
    if (command == 70) {
        state.services->erase(object);
        state.replacement = state.services->object(99,5);
        check(state.replacement != object,"self-delete cannot recycle native node or callback record inside active handler");
    }
}
void count(IsleGameObject*, void* opaque) { ++*static_cast<unsigned*>(opaque); }
void services_preserve_state_and_source_metadata(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize persistent profile once before concrete Services");
    if (!state.initialized()) return;
    auto* session = state.save();
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    check(bool(audio),"real native audio Session owns authored CPU-only fixture resources");
    if (!audio) return;
    isle::game_input::Service input;
    sc::Storage native(1024*1024);
    check(native.create() == ISLE_GAME_OK,"create actual native scene arena");
    {
        sc::Services services(native.game(),native.arena(),{{1,1,1,0,0},{}},input,*audio.session,state);
        check(!services.failed() && &services.save == session && &services.rng == &state.rng,
              "concrete Services borrows one application State without opening/reconstructing it");
        services.controller = 0; services.start_flags = 0x81;
        check(state.controller == 0 && state.title_start_flags == 0x81,"source controller and byte flags remain persistent references");
        auto* first = services.object(1,5,100);
        auto* second = services.object(2,5,100);
        auto* other = services.object(3,6,100);
        check(first && second && other,"native pools grow beyond source seeds");
        Commands first_commands{&services}, second_commands{&services}, other_commands{&services};
        services.set_command_handler(first,handler,&first_commands);
        services.set_command_handler(second,handler,&second_commands);
        services.set_command_handler(other,handler,&other_commands);
        unsigned calls = 0;
        services.process(first,count,&calls,ISLE_GAME_SYNCHRONOUS);
        check(services.send_command_to_link(5,41,other) && services.send_command(first,-2) &&
              isle_game_tick(native.game()) == ISLE_GAME_OK && first_commands.count == 1 &&
              second_commands.count == 1 && other_commands.count == 0 && calls == 0 &&
              first_commands.last_source == other,"link broadcast uses source update links and same builtin/custom FIFO");
        check(services.send_command(first,-3) && isle_game_tick(native.game()) == ISLE_GAME_OK && calls == 1,
              "builtin resume reaches native process rather than invented completion");
        IsleGameObjectMetadata metadata{};
        check(isle_game_object_metadata(native.game(),first,&metadata) == ISLE_GAME_OK && metadata.id == 1 &&
              metadata.update_link == 5 && metadata.priority == 100,"native source object/update metadata is explicit");
        IsleSprite primary{}; primary.width = 4; primary.height = 8; primary.x = 12;
        IsleSprite alternate = primary; alternate.x = 27;
        auto* s1 = services.append_sprite(first,10,primary,7);
        auto* s2 = services.append_sprite(second,11,primary,8);
        check(s1 && s2 && services.set_render(first,{30,6,0x40000000}) &&
              services.set_render(second,{30,6,0x40000000}),"explicit raster resources attach with independent source DL metadata");
        std::array<sc::SpriteDraw,2> draws{};
        std::size_t written = 0;
        check(services.sprite_draws(draws,written) && written == 2 && draws[0].object == first && draws[1].object == second &&
              draws[0].render.link == 30 && draws[0].render.camera_tag == 0x40000000 && draws[0].draw.generation == 7,
              "source after-equal insertion, DL link/camera tag and dynamic generation survive native composition");
        check(services.move_to_head(second) && services.sprite_draws(draws,written) && draws[0].object == second &&
              services.move_to_tail(second) && services.sprite_draws(draws,written) && draws[1].object == second,
              "head/tail ordering changes only the source render ordering");
        check(services.replace_sprite(s1,42,alternate,11) && services.sprite_draws(draws,written) &&
              draws[0].draw.resource == 42 && draws[0].draw.generation == 11 && draws[0].draw.view->x == 27,
              "full native source descriptor rebind selects explicit producer slot/generation");
        check(services.send_command(first,-4) && isle_game_tick(native.game()) == ISLE_GAME_OK && services.sprite_count() == 1 &&
              services.send_command(first,-5) && isle_game_tick(native.game()) == ISLE_GAME_OK && services.sprite_count() == 2,
              "builtin hidden state controls actual sprite admission");
        std::array<sc::RenderOrderEntry,4> order{};
        check(services.render_order(30,order,written) && written == 2 &&
              order[0].object == first && order[1].object == second,
              "read-only order projects the existing equal-priority draw list");
        auto* later_world = services.object(31,9);
        auto* fume = services.object(32,4);
        check(later_world && fume && services.set_render(later_world,{30,6,UINT32_MAX}) &&
              services.set_render(fume,{30,7,UINT32_MAX}) &&
              services.render_order(30,order,written) && written == 4 &&
              order[0].object == fume && order[1].object == first &&
              order[2].object == second && order[3].object == later_world,
              "mixed source owners use global priority then after-equal insertion, not family order");
        check(services.send_command(second,-4) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
              services.render_order(30,order,written) && written == 4 && order[2].object == second &&
              services.sprite_count() == 1,
              "hidden active owners remain in render-order projection for complete model preflight");
        const auto sentinel = order;
        written = 99;
        check(!services.render_order(30,std::span(order).first(3),written) && written == 0 &&
              order[0].object == sentinel[0].object && order[3].object == sentinel[3].object &&
              !services.failed(),
              "render-order capacity rejection is atomic and read-only without sticky scene failure");
        check(!services.render_order(32,order,written) && written == 0 &&
              services.move_to_head(later_world) && services.render_order(30,order,written) &&
              order[1].object == later_world && services.move_to_tail(later_world) &&
              services.render_order(30,order,written) && order[3].object == later_world,
              "projection rejects invalid links and follows existing head/tail mutations without another registry");
        services.erase(fume); services.erase(later_world);
        check(services.send_command(second,-5) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
              services.render_order(30,order,written) && written == 2 &&
              order[0].object == first && order[1].object == second,
              "actual retirement removes mixed owners from the same projected list");
        check(services.send_command(first,70) && services.send_command(first,71) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
              first_commands.count == 2 && first_commands.values[1] == 70 && services.sprite_count() == 1 && !services.failed(),
              "custom self-deletion stops suffix dispatch and joins before queue/record recycling");
        check(!session->set_player_flag(16,true),"scene mutates the persistent real profile in RAM");
        draws[0].object = other;
        written = 99;
        check(!services.sprite_draws(std::span<sc::SpriteDraw>(draws).first(0),written) &&
              written == 0 && draws[0].object == other && services.failed(),
              "draw capacity rejects atomically before publication");
        const std::string first_error = services.error();
        services.fail("later source error");
        check(first_error == services.error() && !services.exit_requested(),
              "first diagnostic is retained and failure never masquerades as source scene completion");
    }
    IsleGameCounts counts{};
    check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 && counts.processes == 0 && counts.sprites == 0,
          "Services destruction retires all scene-native owners but not application services");
    check(state.save() == session && session->snapshot().value.player_flag(16).value &&
          audio_owner.submits == 0 && audio_owner.finishes == 0 && audio_owner.retired == 0,
          "scene destruction preserves real profile/RNG/audio owners without audio drain/pump");
    auto contender = isle::save::GameSession::open(profile.path,2);
    check(!contender && contender.store_error.code == isle::save::StoreErrc::lock_busy,
          "persistent profile lock remains held across actual Services destruction");
}
struct Lifecycle {
    sc::Services* services = nullptr;
    IsleGame* game = nullptr;
    IsleGameModel* model = nullptr;
    std::array<IsleGameProcess*,2> processes{};
    std::size_t process_count = 0;
    void* native_context = nullptr;
    void* update_context = nullptr;
    IsleGameObject* replacement = nullptr;
    IsleGameObject* source = nullptr;
    IsleGameObject* target = nullptr;
    std::array<int,16> events{};
    unsigned event_count = 0, retiring = 0, joined = 0, started = 0, continued = 0;
    unsigned custom = 0, after_join = 0, unexpected = 0;
    bool handler_active = false, joined_in_handler = false, direct_in_handler = false, reject_late = false;
    bool park_in_handler = false, fault_in_handler = false;
};
void lifecycle_event(Lifecycle& context, int event) noexcept {
    check(context.event_count < context.events.size(),"lifecycle trace capacity");
    if (context.event_count < context.events.size()) context.events[context.event_count++] = event;
}
void lifecycle_retiring(IsleGameObject* object, void* user) noexcept {
    auto& context = *static_cast<Lifecycle*>(user);
    check(context.retiring == 0 && context.joined == 0 &&
          engine_model_before_join(object,context.model,&context,context.update_context,-13),
          "Services retiring observes the actual intact model and stable native/actor callback contexts once");
    check(engine_object_process_count(object) == context.process_count,
          "Services retiring runs before any process is unlinked");
    for (std::size_t i = 0; i < context.process_count; ++i)
        check(engine_process_alive(context.processes[i]),"Services retiring runs before native process retirement");
    check(engine_process_waiting(context.processes[0]),
          "Services retiring observes the real parked continuation before its join");
    sc::RenderMetadata render{};
    check(!context.services->render_metadata(object,render),"actual pre-retirement closes Services render admission");
    ++context.retiring;
    lifecycle_event(context,30);
}
void lifecycle_joined(IsleGameObject* object, void* user) noexcept {
    auto& context = *static_cast<Lifecycle*>(user);
    check(context.retiring == 1 && context.joined == 0 &&
          engine_model_after_join(object,context.model,&context,context.update_context),
          "Services joined observes actual native payload removal before owner context recycling");
    for (std::size_t i = 0; i < context.process_count; ++i)
        check(engine_process_joined(context.processes[i]),
              "Services joined is after actual continuation destruction, not a requested-delete notification");
    context.joined_in_handler = context.handler_active;
    ++context.joined;
    lifecycle_event(context,40);
}
struct SecondaryLifecycle {
    Lifecycle* primary;
    unsigned retiring = 0, joined = 0;
};
void secondary_retiring(IsleGameObject*, void* user) noexcept {
    auto& context = *static_cast<SecondaryLifecycle*>(user);
    check(context.primary->retiring == 0 && context.primary->joined == 0 &&
          engine_model_alive(context.primary->model),
          "secondary lifecycle deregisters before primary retirement and native payload removal");
    ++context.retiring;
}
void secondary_joined(IsleGameObject*, void* user) noexcept {
    auto& context = *static_cast<SecondaryLifecycle*>(user);
    check(context.primary->retiring == 1 && context.primary->joined == 0 &&
          !engine_model_alive(context.primary->model) &&
          engine_process_joined(context.primary->processes[0]),
          "secondary joined callback sees real join before the primary owner callback");
    ++context.joined;
}
// These process frames retain only trivial state across the native C fence.
void lifecycle_sleep(IsleGameObject*, void* user) noexcept {
    auto* context = static_cast<Lifecycle*>(user);
    ++context->started;
    check(isle_game_wait(context->game,100) == ISLE_GAME_OK,"park real Services continuation");
    ++context->continued;
}
void lifecycle_fault(IsleGameObject*, void* user) noexcept {
    ohWait(1); // The genuine native synchronous-wait fault must not return.
    ++static_cast<Lifecycle*>(user)->continued;
}
void lifecycle_dispatch_process(IsleGameObject*, void* user) noexcept {
    auto* context = static_cast<Lifecycle*>(user);
    context->services->process_commands(context->target);
    ++context->continued;
}
void lifecycle_delete_update(IsleGameObject* object, void* user) noexcept {
    auto* context = static_cast<Lifecycle*>(user);
    context->services->erase(object);
    check(context->retiring == 0 && context->joined == 0 && engine_model_alive(context->model),
          "Services self-delete request retains the current callback/model until actual deferred teardown");
    if (context->reject_late)
        check(!context->services->set_lifecycle(object,{count,count,&context->unexpected}),
              "late lifecycle replacement rejects atomically while current deletion is deferred");
    lifecycle_event(*context,20);
}
void lifecycle_command(IsleGameObject* object, std::int32_t command, IsleGameObject* source, void* user) noexcept {
    auto* context = static_cast<Lifecycle*>(user);
    context->handler_active = true;
    check(source == context->source,"lifecycle command retains its actual queued source owner");
    ++context->custom;
    lifecycle_event(*context,command);
    if (context->fault_in_handler) {
        ohWait(1);
        ++context->continued;
    }
    if (context->park_in_handler) {
        check(isle_game_wait(context->game,100) == ISLE_GAME_OK,"park inside actual custom command dispatch");
        ++context->continued;
    }
    if (context->direct_in_handler) {
        engine_delete_object_direct(object);
        check(context->joined == 1 && context->joined_in_handler,
              "direct native deletion notifies joined during the still-live custom command dispatch");
        context->replacement = context->services->object(99);
        check(context->replacement == object && engine_object_update_context(context->replacement) != context->native_context,
              "native node may reuse only after join, but Services callback record cannot recycle inside dispatch");
        ++context->after_join;
        lifecycle_event(*context,50);
    }
    context->handler_active = false;
}
IsleGameObject* lifecycle_object(sc::Services& services, Lifecycle& context) {
    context.services = &services;
    context.game = services.game;
    auto* object = services.object(1);
    context.target = object;
    check(object != nullptr,"create lifecycle-owned native object");
    if (object == nullptr) throw std::runtime_error("cannot create lifecycle fixture object");
    engine_set_actor_payload(object,&context);
    context.native_context = engine_object_update_context(object);
    context.update_context = context.native_context;
    const IsleGameModelNodeInit node{UINT32_MAX,{{7,-13,11},{0,0,0},{1,1,1}},ISLE_GAME_MODEL_CONTEXTUAL_RPY};
    check(isle_game_attach_model(services.game,object,&node,1,&context.model) == ISLE_GAME_OK &&
          services.set_render(object,{4,9,0xffffffffu}) &&
          services.set_lifecycle(object,{lifecycle_retiring,lifecycle_joined,&context}),
          "compose lifecycle observers without replacing Services native ownership hooks");
    context.processes[0] = services.process(object,lifecycle_sleep,&context);
    context.process_count = 1;
    check(context.processes[0] && isle_game_tick(services.game) == ISLE_GAME_OK &&
          context.started == 1 && context.retiring == 0 && context.joined == 0,
          "real model and parked Services continuation stay active before retirement");
    return object;
}
void services_secondary_lifecycle_preserves_owner(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1), "initialize secondary lifecycle profile");
    if (!state.initialized()) return;
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    check(bool(audio), "create secondary lifecycle CPU audio owner");
    if (!audio) return;
    isle::game_input::Service input;
    for (int mode : {0, 1, 2, 3}) {
        sc::Storage native(1024 * 1024);
        check(native.create() == ISLE_GAME_OK, "create secondary lifecycle native arena");
        Lifecycle primary{};
        SecondaryLifecycle secondary{&primary};
        unsigned foreign_calls = 0;
        {
            sc::Services services(native.game(), native.arena(), {{1,1,0,0,0},{}},
                                  input, *audio.session, state);
            auto* object = lifecycle_object(services, primary);
            check(services.observe_lifecycle(object, {secondary_retiring, secondary_joined, &secondary}),
                  "secondary observer coexists with primary native model/process owner");
            if (mode == 1) {
                check(services.unobserve_lifecycle(object, &secondary),
                      "same-identity detach removes only the secondary observer");
            } else if (mode == 2) {
                check(!services.observe_lifecycle(object, {count, count, &foreign_calls}) && services.failed(),
                      "occupied secondary slot rejects foreign replacement without changing its owner");
            } else if (mode == 3) {
                check(!services.unobserve_lifecycle(object, &foreign_calls) && services.failed(),
                      "foreign identity cannot detach the registered observer");
                const std::string first_error = services.error();
                check(services.unobserve_lifecycle(object, &secondary) && services.failed() &&
                      first_error == services.error(),
                      "same-identity detach remains possible after sticky failure without healing it");
            }
            check(isle_game_delete_object(native.game(), object) == ISLE_GAME_OK &&
                  primary.retiring == 1 && primary.joined == 1 && primary.continued == 0 &&
                  engine_process_joined(primary.processes[0]) && foreign_calls == 0,
                  "real deletion preserves primary retirement and joins the actual parked process");
            const unsigned expected = mode == 0 || mode == 2 ? 1u : 0u;
            check(secondary.retiring == expected && secondary.joined == expected,
                  "only the registered attached secondary receives actual native lifecycle events");
            if (mode < 2) {
                auto* reused = services.object(9);
                check(reused && engine_object_update_context(reused) == primary.native_context,
                      "ordinary publication actually reuses the joined Services record");
                services.erase(reused);
                check(primary.retiring == 1 && primary.joined == 1 &&
                      secondary.retiring == expected && secondary.joined == expected && !services.failed(),
                      "reused native record inherits neither primary nor secondary callbacks");
            }
        }
        check(native.destroy() == ISLE_GAME_OK, "destroy secondary lifecycle native arena");
    }
}
struct AbaDispatch {
    sc::Services* services = nullptr;
    IsleGame* game = nullptr;
    IsleGameObject* target = nullptr;
    std::int32_t command = 0;
    unsigned entered = 0, returned = 0, finished = 0;
    bool release = false;
};
void aba_command(IsleGameObject*, std::int32_t command, IsleGameObject*, void* user) noexcept {
    auto* context = static_cast<AbaDispatch*>(user);
    check(command == context->command,"ABA dispatch retains its own queued command");
    ++context->entered;
    while (!context->release)
        check(isle_game_wait(context->game,1) == ISLE_GAME_OK,"park actual ABA command continuation");
    ++context->returned;
}
void aba_dispatch(IsleGameObject*, void* user) noexcept {
    auto* context = static_cast<AbaDispatch*>(user);
    context->services->process_commands(context->target);
    ++context->finished;
}
void services_dispatch_owner_native_address_aba(sc::Services& services) {
    auto* target_t = services.object(101);
    auto* caller_a = services.object(102);
    auto* target_v = services.object(103);
    check(target_t && caller_a && target_v,"create registered ABA targets and original native caller");
    if (!target_t || !caller_a || !target_v) throw std::runtime_error("cannot create ABA owners");
    void* const record_t = engine_object_update_context(target_t);
    void* const record_v = engine_object_update_context(target_v);
    check(services.set_update(target_t,nullptr,nullptr) && services.set_update(target_v,nullptr,nullptr),
          "only actual parked callers dispatch the ABA target queues");
    AbaDispatch a{&services,services.game,target_t,41};
    AbaDispatch u{&services,services.game,target_v,42};
    check(services.set_command_handler(target_t,aba_command,&a) &&
          services.set_command_handler(target_v,aba_command,&u),"install independent ABA command contexts");
    auto* process_a = services.process(caller_a,aba_dispatch,&a,ISLE_GAME_STACKFUL,3);
    check(process_a && services.send_command(target_t,41) && isle_game_tick(services.game) == ISLE_GAME_OK &&
          a.entered == 1 && a.returned == 0,"registered A parks inside T's real command dispatch");
    services.erase(target_t);
    IsleGameObject* caller_u = nullptr;
    check(isle_game_add_object(services.game,104,0,0,nullptr,nullptr,&caller_u) == ISLE_GAME_OK &&
          caller_u == target_t,"unregistered native U actually reuses retired T's native address");
    if (!caller_u) throw std::runtime_error("cannot create unregistered ABA caller");
    IsleGameProcess* process_u = nullptr;
    check(isle_game_add_process(services.game,caller_u,aba_dispatch,&u,ISLE_GAME_STACKFUL,2,&process_u) ==
              ISLE_GAME_OK && services.send_command(target_v,42) &&
          isle_game_tick(services.game) == ISLE_GAME_OK && u.entered == 1 && u.returned == 0,
          "unregistered U parks inside V while retained retired T still has U's native address");
    services.erase(target_v);
    services.erase(caller_a);
    check(engine_process_joined(process_a) && a.returned == 0 && a.finished == 0,
          "actual A join retires its own T dispatch without completing U's independent frame");
    auto* joined_a_record = services.object(105);
    auto* unrelated_r = services.object(106);
    check(joined_a_record && unrelated_r && engine_object_update_context(joined_a_record) != record_t &&
          engine_object_update_context(unrelated_r) == record_t,"registered unrelated R actually reuses retired T's Services record");
    // Consume the one command node released by A/T before retiring R. Keeping
    // it queued makes the failure-before path safe to finish: V's suspended
    // command node has no recycled free-list suffix to traverse after release.
    auto* held_queue = services.object(107);
    check(held_queue && services.set_update(held_queue,nullptr,nullptr) &&
          services.send_command(held_queue,43),"retain independent command storage throughout the ABA observation");
    services.erase(unrelated_r);
    check(engine_object_alive(caller_u) && engine_process_waiting(process_u) &&
          u.returned == 0 && u.finished == 0,"unregistered U remains genuinely parked across unrelated R's actual join");
    auto* probe_one = services.object(108);
    auto* probe_two = services.object(109);
    check(probe_one && probe_two && engine_object_update_context(probe_one) != record_v &&
          engine_object_update_context(probe_two) != record_v,
          "unrelated R join must not certify U or recycle V's pending command queue/Services record");
    if (probe_one) services.set_update(probe_one,nullptr,nullptr);
    if (probe_two) services.set_update(probe_two,nullptr,nullptr);
    // The unregistered caller returns normally; target retirement alone never
    // supplies its completion proof, even during final Services destruction.
    u.release = true;
    check(isle_game_tick(services.game) == ISLE_GAME_OK && u.entered == 1 && u.returned == 1 && u.finished == 1 &&
          engine_process_joined(process_u) && !services.failed(),
          "U's actual return ends its dispatch exactly once without inheriting another owner's queue");
    check(isle_game_delete_object(services.game,caller_u) == ISLE_GAME_OK,
          "retire the fixture-owned unregistered native caller after its real frame completes");
}

void services_lifecycle_composes_delete_paths(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize lifecycle profile");
    if (!state.initialized()) return;
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    check(bool(audio),"create lifecycle CPU-only audio resource owner");
    if (!audio) return;
    isle::game_input::Service input;
    for (int mode : {0,1,2,3,4,5,6}) {
        sc::Storage native(1024*1024);
        check(native.create() == ISLE_GAME_OK,"create lifecycle native arena");
        Lifecycle context{};
        {
            sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
            auto* object = lifecycle_object(services,context);
            context.source = services.object(2,1);
            check(services.set_command_handler(object,lifecycle_command,&context),"install real custom command handler");
            if (mode == 0) {
                check(services.send_command(object,21,context.source) && services.send_command(object,-1,context.source) &&
                      services.send_command(object,22,context.source) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
                      context.custom == 1 && context.retiring == 1 && context.joined == 1 &&
                      context.event_count == 3 && context.events[0] == 21 && context.events[1] == 30 &&
                      context.events[2] == 40 && !context.joined_in_handler && !services.failed(),
                      "standard source command -1 defers current deletion and stops the queued custom suffix");
            } else if (mode == 1 || mode == 5) {
                check(services.send_command(object,22,context.source),"queue custom command before direct retirement");
                if (mode == 5)
                    check(services.set_lifecycle(object,{}),"all-null clears external observers but not Services ownership");
                check(isle_game_delete_object(native.game(),object) == ISLE_GAME_OK && context.custom == 0,
                      "direct public native deletion bypasses no ownership hook and does not execute queued commands");
                auto* replacement = services.object(99);
                unsigned calls = 0;
                check(replacement == object && services.set_command_handler(replacement,
                    [](IsleGameObject*,std::int32_t command,IsleGameObject*,void* user) noexcept {
                        check(command == 23,"recycled Services queue contains only its new command");
                        ++*static_cast<unsigned*>(user);
                    },&calls) && services.send_command(replacement,23) &&
                    isle_game_tick(native.game()) == ISLE_GAME_OK && calls == 1,
                    "direct delete preserves Services queue cleanup and clean native/record reuse");
                services.erase(replacement);
                check(context.retiring == (mode == 5 ? 0u : 1u) && context.joined == (mode == 5 ? 0u : 1u),
                      "cleared or prior-incarnation lifecycle observers cannot leak into a reused owner");
            } else if (mode == 2) {
                context.direct_in_handler = true;
                check(services.send_command(object,21,context.source) && services.send_command(object,22,context.source) &&
                      services.process_commands(object) && context.custom == 1 && context.after_join == 1 &&
                      context.event_count == 4 && context.events[0] == 21 && context.events[1] == 30 &&
                      context.events[2] == 40 && context.events[3] == 50,
                      "actual direct GAME deletion inside a custom dispatch retains userdata and cancels the old queue");
                auto* after_dispatch = services.object(100);
                check(after_dispatch && engine_object_update_context(after_dispatch) == context.native_context,
                      "Services recycles the old callback record only after its joined observer and command dispatch return");
                unsigned calls = 0;
                check(services.set_command_handler(context.replacement,
                    [](IsleGameObject*,std::int32_t command,IsleGameObject*,void* user) noexcept {
                        check(command == 23,"replacement did not inherit the retiring queue suffix");
                        ++*static_cast<unsigned*>(user);
                    },&calls) && services.send_command(context.replacement,23) &&
                    isle_game_tick(native.game()) == ISLE_GAME_OK && calls == 1 && !services.failed(),
                    "replacement command processing remains independent while old observer userdata is still owned");
            } else if (mode == 3 || mode == 4) {
                context.reject_late = mode == 4;
                context.update_context = &context;
                check(services.set_update(object,lifecycle_delete_update,&context) &&
                      isle_game_tick(native.game()) == ISLE_GAME_OK &&
                      context.retiring == 1 && context.joined == 1 && context.unexpected == 0 &&
                      context.event_count == 3 && context.events[0] == 20 && context.events[1] == 30 &&
                      context.events[2] == 40 && services.failed() == (mode == 4),
                      "Services erase preserves deferred current lifetime and rejects late observer replacement atomically");
            } else {
                IsleGameObject* unregistered = nullptr;
                check(isle_game_add_object(native.game(),3,2,0,nullptr,nullptr,&unregistered) == ISLE_GAME_OK &&
                      !services.set_lifecycle(unregistered,{count,count,&context.unexpected}),
                      "Services refuses to install lifecycle observers on an unregistered native owner");
                services.erase(object);
                check(context.retiring == 1 && context.joined == 1 && context.unexpected == 0,
                      "invalid lifecycle installation cannot replace a registered owner's observers");
                check(isle_game_delete_object(native.game(),unregistered) == ISLE_GAME_OK,
                      "retire fixture-owned unregistered native object");
            }
        }
        IsleGameCounts counts{};
        check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 &&
              counts.processes == 0 && counts.models == 0 && context.continued == 0 && context.unexpected == 0,
              "all Services delete paths join parked work and retain neither queues, native owners nor external callbacks");
    }
    for (bool fault : {false,true}) {
        sc::Storage native(1024*1024);
        check(native.create() == ISLE_GAME_OK,"create destructor lifecycle native arena");
        Lifecycle context{};
        {
            sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
            auto* object = lifecycle_object(services,context);
            if (fault) {
                context.processes[1] = services.process(object,lifecycle_fault,&context,ISLE_GAME_SYNCHRONOUS,0);
                context.process_count = 2;
                check(context.processes[1] && isle_game_tick(native.game()) == ISLE_GAME_EXECUTION_FAILURE &&
                      context.retiring == 0 && context.joined == 0 && engine_model_alive(context.model),
                      "native callback failure leaves Services owner/payload intact until actual fault destruction");
            }
            check(services.send_command(object,22),"retain queued userdata until real destructor retirement");
            if (fault) {
                check(services.erase(object) == ISLE_GAME_EXECUTION_FAILURE &&
                      isle_game_status(native.game()) == ISLE_GAME_EXECUTION_FAILURE && !services.failed() &&
                      context.retiring == 1 && context.joined == 1 &&
                      engine_process_joined(context.processes[0]) && engine_process_joined(context.processes[1]),
                      "actual faulted-game erase must join native ownership, preserve its original fault and not invent a Services failure");
                const std::string native_failure = isle_game_error(native.game());
                check(services.tick() == ISLE_GAME_EXECUTION_FAILURE && services.failed() &&
                      !native_failure.empty(),
                      "scene traversal observes the retained native fault after real owner cleanup");
                services.fail("later scene cleanup failure");
                check(native_failure == services.error(),
                      "the first native traversal diagnostic survives later scene failure reporting");
            }
        }
        IsleGameCounts counts{};
        check(context.retiring == 1 && context.joined == 1 && context.custom == 0 && context.continued == 0 &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 &&
              counts.processes == 0 && counts.models == 0,
              "normal/fault Services destruction notifies real native pre/joined events and releases pending queues");
    }
    for (int mode : {0,1,2,3}) {
        sc::Storage native(1024*1024);
        check(native.create() == ISLE_GAME_OK,"create pending command lifecycle native arena");
        Lifecycle context{};
        {
            sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
            auto* object = lifecycle_object(services,context);
            check(services.set_command_handler(object,lifecycle_command,&context),"install pending native command handler");
            if (mode == 1) {
                context.fault_in_handler = true;
                check(services.send_command(object,21) && services.send_command(object,22) &&
                      isle_game_tick(native.game()) == ISLE_GAME_EXECUTION_FAILURE &&
                      context.custom == 1 && context.retiring == 0 && context.joined == 0,
                      "real synchronous command fault abandons its command frame without early retirement");
            } else {
                context.park_in_handler = true;
                check(services.set_update(object,nullptr,nullptr),"dispatch queued commands only from the selected stackful frame");
                context.update_context = nullptr;
                auto* dispatch_owner = mode == 0 ? object : services.object(2,1);
                context.source = mode == 0 ? nullptr : dispatch_owner;
                auto* dispatch = services.process(dispatch_owner,lifecycle_dispatch_process,&context,ISLE_GAME_STACKFUL,2);
                if (mode == 0) {
                    context.processes[1] = dispatch;
                    context.process_count = 2;
                }
                check(dispatch && services.send_command(object,21,context.source) &&
                      services.send_command(object,22,context.source) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
                      context.custom == 1 && context.handler_active && context.retiring == 0,
                      "actual custom command dispatch remains parked with its queue and observer context live");
                services.erase(object);
                check(context.retiring == 1 && context.joined == 1 && context.continued == 0,
                      "actual whole-object join notifies while never resuming the parked command body");
                auto* replacement = services.object(99);
                if (mode == 0) {
                    check(replacement && engine_object_update_context(replacement) == context.native_context,
                          "self-owned parked command frame is gone at actual join, permitting record reuse");
                    unsigned calls = 0;
                    check(services.set_command_handler(replacement,
                        [](IsleGameObject*,std::int32_t command,IsleGameObject*,void* user) noexcept {
                            check(command == 23,"joined parked dispatch did not retain its pending queue suffix");
                            ++*static_cast<unsigned*>(user);
                        },&calls) && services.send_command(replacement,23) &&
                        isle_game_tick(native.game()) == ISLE_GAME_OK && calls == 1,
                        "joined parked dispatch releases its processing queue before replacement command admission");
                    services.erase(replacement);
                } else {
                    check(replacement && engine_object_update_context(replacement) != context.native_context &&
                          engine_process_alive(dispatch) && engine_process_has_continuation(dispatch),
                          "different-object pending command retains its callback record until its own native caller joins");
                    if (mode == 3) {
                        services.erase(dispatch_owner);
                        check(engine_process_joined(dispatch),
                              "external dispatch caller actually joins before its retained target record can recycle");
                        auto* joined_caller = services.object(100);
                        auto* joined_target = services.object(101);
                        check(joined_caller && joined_target && engine_object_update_context(joined_target) == context.native_context &&
                              !services.failed(),
                              "actual external caller join reclaims the abandoned target queue/record without restarting live work");
                    }
                }
            }
        }
        IsleGameCounts counts{};
        check(context.retiring == 1 && context.joined == 1 && context.custom == 1 && context.continued == 0 &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 &&
              counts.processes == 0 && counts.models == 0,
              "command-fault and cross-object pending frames retain their owners through all real joins, then reclaim queues");
    }
    {
        sc::Storage native(1024*1024);
        check(native.create() == ISLE_GAME_OK,"create failed-scope observer-detach arena");
        Lifecycle context{};
        {
            sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
            auto* object = lifecycle_object(services,context);
            services.fail("source failure before borrowed observer teardown");
            const std::string first_error = services.error();
            check(!services.set_lifecycle(object,{count,count,&context.unexpected}) &&
                  services.failed() && first_error == services.error(),
                  "failed scene cannot install new lifecycle work or replace its original failure");
            check(services.set_lifecycle(object,{}) && services.failed() && first_error == services.error(),
                  "validated all-null detach must release borrowed callbacks without healing scene failure");
            check(isle_game_delete_object(native.game(),object) == ISLE_GAME_OK &&
                  context.retiring == 0 && context.joined == 0 && context.unexpected == 0 &&
                  engine_process_joined(context.processes[0]) && context.continued == 0,
                  "detached failed-scope observer survives deletion or real parked continuation failed to join");
            IsleGameCounts counts{};
            check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK &&
                  counts.objects == 0 && counts.processes == 0 && counts.models == 0 && counts.model_nodes == 0,
                  "failed-scope detach removed native ownership hooks or leaked native model/process storage");
        }
        check(native.destroy() == ISLE_GAME_OK,"destroy joined failed-scope observer arena");
    }
    {
        sc::Storage native(1024*1024);
        check(native.create() == ISLE_GAME_OK,"create native/Services address-ABA arena");
        sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
        services_dispatch_owner_native_address_aba(services);
    }
}

// These are real Services/GObj/canonical-payload owners, not queue callback
// echoes. Native identity reuse is checked independently of semantic fields.
struct SourceRecord {
    IsleActorSource source{};
    std::array<IsleGameObject**,2> fields{&source.apple,&source.interactionTarget};
    IsleGameObject* object = nullptr;
    IsleGameModel* model = nullptr;
};
void source_record(sc::Services& services, SourceRecord& record, unsigned id) {
    record.object = services.object(id);
    const IsleGameModelNodeInit node{UINT32_MAX,{{1,2,3},{0,0,0},{1,1,1}},ISLE_GAME_MODEL_CONTEXTUAL_RPY};
    check(record.object && isle_game_attach_model(services.game,record.object,&node,1,&record.model) == ISLE_GAME_OK &&
          isle_actor_source_bind(services.game,record.object,&record.source,&services.rng,&record) == ISLE_GAME_OK &&
          services.source_owner_register(record.object,record.fields),"register actual canonical source/model owner");
}
struct SourceDelivery {
    sc::Services* services = nullptr;
    SourceRecord* receiver = nullptr;
    IsleGameObject* sender = nullptr;
    unsigned calls = 0, returned = 0;
    bool park = false;
};
void source_delivery(IsleGameObject* object, std::int32_t command, IsleGameObject* sender, void* user) noexcept {
    auto* context = static_cast<SourceDelivery*>(user);
    auto& services = *context->services;
    ++context->calls;
    check(sender == context->sender && !services.source_owner_collectable(sender) &&
          !services.source_owner_release(sender),"in-flight retired sender cannot collect inside manual handler");
    if (context->park) {
        check(isle_game_wait(services.game,100) == ISLE_GAME_OK,"park actual in-flight source delivery");
        ++context->returned;
        return;
    }
    if (command == 73) {
        check(services.source_reference_assign(object,&context->receiver->source.interactionTarget,sender),
              "adopt actual canonical target before finishing delivered credit");
        check(services.source_command_before_transfer(object) && services.source_command_before_transfer(object) &&
              services.source_owner_borrows(sender).fields == 1 &&
              services.source_owner_borrows(sender).queued == 1,
              "explicit finish settles current once while preserving ordinary FIFO suffix");
    } else {
        check(command == 74 && services.source_owner_borrows(sender).queued == 1,
              "ordinary suffix arrives with its own in-flight credit");
    }
}
void source_dispatch(IsleGameObject*, void* user) noexcept {
    auto* context = static_cast<SourceDelivery*>(user);
    context->services->process_commands(context->receiver->object);
    ++context->returned;
}
void services_source_owners(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize source-owner profile");
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    if (!audio || !state.initialized()) throw std::runtime_error("source-owner fixture admission");
    isle::game_input::Service input;
    sc::Storage native(1024*1024);
    check(native.create() == ISLE_GAME_OK,"create source-owner native arena");
    sc::Services services(native.game(),native.arena(),{{2,2,0,0,0},{}},input,*audio.session,state);
    SourceRecord sender, receiver, alternate;
    source_record(services,sender,201); source_record(services,receiver,202); source_record(services,alternate,203);
    SourceDelivery delivery{&services,&receiver,sender.object};
    check(services.set_command_handler(receiver.object,source_delivery,&delivery) &&
          services.send_command(receiver.object,73,sender.object) &&
          services.send_command(receiver.object,74,sender.object) &&
          services.source_owner_borrows(sender.object).queued == 2,"all custom commands acquire actual successful-enqueue borrows");
    services.erase(sender.object);
    IsleActorSource* expired = nullptr;
    check(isle_actor_source_get(services.game,sender.object,&expired) != ISLE_GAME_OK && !expired &&
          !services.source_owner_collectable(sender.object),"held sender is identity-only after real native retirement");
    auto* pressure = services.object(204);
    check(pressure && pressure != sender.object,"native allocator cannot alias queued retired source");
    check(services.process_commands(receiver.object) && delivery.calls == 2 &&
          services.source_owner_borrows(sender.object).queued == 0 &&
          services.source_owner_borrows(sender.object).fields == 1 &&
          receiver.source.interactionTarget == sender.object &&
          !services.source_owner_collectable(sender.object),"delivery adopts persistent actual target without releasing semantic source");
    check(services.source_reference_assign(receiver.object,&receiver.source.apple,sender.object) &&
          services.source_owner_borrows(sender.object).fields == 2 &&
          services.source_reference_assign(receiver.object,&receiver.source.apple,sender.object) &&
          services.source_owner_borrows(sender.object).fields == 2,"same-field assignment does not double borrow");
    check(services.source_reference_assign(receiver.object,&receiver.source.interactionTarget,alternate.object) &&
          services.source_owner_borrows(sender.object).fields == 1 &&
          services.source_owner_borrows(alternate.object).fields == 1 &&
          services.source_reference_assign(receiver.object,&receiver.source.apple,nullptr) &&
          services.source_owner_collectable(sender.object) && services.source_owner_release(sender.object),
          "replacement and NULL release old borrows exactly once");
    auto* reused = services.object(205);
    check(reused == sender.object,"final joined source release returns actual address to native allocator");
    services.erase(receiver.object); // Closes its owned target, not other owners' fields.
    check(!receiver.source.interactionTarget && services.source_owner_borrows(alternate.object).fields == 0 &&
          services.source_owner_release(receiver.object),"receiver retirement closes actual canonical field");
    services.erase(alternate.object);
    check(services.source_owner_release(alternate.object),"release alternate joined semantic owner");
    services.erase(pressure); services.erase(reused);

    SourceRecord cycle_a, cycle_b;
    source_record(services,cycle_a,206); source_record(services,cycle_b,207);
    check(services.source_reference_assign(cycle_a.object,&cycle_a.source.apple,cycle_b.object) &&
          services.source_reference_assign(cycle_b.object,&cycle_b.source.interactionTarget,cycle_a.object) &&
          services.send_command(cycle_b.object,12345,cycle_a.object),"cross-owner cycle and arbitrary custom sender enqueue");
    services.erase(cycle_a.object);
    check(!cycle_a.source.apple && cycle_b.source.interactionTarget == cycle_a.object &&
          !services.source_owner_collectable(cycle_a.object) &&
          services.source_owner_borrows(cycle_a.object).queued == 1,
          "sender retirement does not eagerly clear other receiver's canonical fields or queued notifications");
    services.erase(cycle_b.object);
    check(!cycle_b.source.interactionTarget && services.source_owner_borrows(cycle_a.object).queued == 0 &&
          services.source_owner_release(cycle_a.object) && services.source_owner_release(cycle_b.object),
          "receiver retirement breaks field cycle and cancels each queued credit once");

    SourceRecord parked_sender, parked_receiver;
    source_record(services,parked_sender,208); source_record(services,parked_receiver,209);
    auto* caller = services.object(210);
    SourceDelivery parked{&services,&parked_receiver,parked_sender.object,0,0,true};
    check(services.set_update(parked_receiver.object,nullptr,nullptr) &&
          services.set_command_handler(parked_receiver.object,source_delivery,&parked) &&
          services.process(caller,source_dispatch,&parked) &&
          services.send_command(parked_receiver.object,73,parked_sender.object) &&
          isle_game_tick(services.game) == ISLE_GAME_OK && parked.calls == 1,"park real cross-object source command continuation");
    services.erase(parked_sender.object); services.erase(parked_receiver.object);
    check(services.source_owner_borrows(parked_sender.object).queued == 1 &&
          !services.source_owner_collectable(parked_sender.object) &&
          !services.source_owner_collectable(parked_receiver.object),
          "receiver join alone cannot close external caller's active dispatch token");
    services.erase(caller);
    check(!parked.returned && services.source_owner_borrows(parked_sender.object).queued == 0 &&
          services.source_owner_release(parked_sender.object) &&
          services.source_owner_release(parked_receiver.object),"actual caller join closes abandoned active borrow without unwinding");

    SourceRecord failed_sender, failed_receiver;
    source_record(services,failed_sender,211); source_record(services,failed_receiver,212);
    services.fail("authored source enqueue rejection");
    check(!services.send_command(failed_receiver.object,99,failed_sender.object) &&
          services.source_owner_borrows(failed_sender.object).queued == 0,"failed enqueue records no semantic borrow");
    services.erase(failed_sender.object);
    check(services.source_owner_release(failed_sender.object),"failed enqueue cannot pin an otherwise collectable source");
    services.erase(failed_receiver.object);
    check(services.source_owner_release(failed_receiver.object),"failed scene permits joined source ownership release");
}
void adopt_target(IsleGameObject* object, std::int32_t, IsleGameObject* sender, void* user) noexcept {
    auto& context=*static_cast<SourceDelivery*>(user);
    auto& receiver=*context.receiver;
    auto& services=*context.services;
    check(services.source_reference_assign(object,&receiver.source.interactionTarget,sender),
          "actual canonical target assignment failed");
}
void services_reject_unregistered_sender(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize source-admission profile");
    AudioOwner audio_owner; auto audio=audio_owner.create();
    if (!audio || !state.initialized()) throw std::runtime_error("source-admission fixture");
    isle::game_input::Service input;
    sc::Storage native(1024*1024);
    check(native.create()==ISLE_GAME_OK,"create source-admission native arena");
    sc::Services services(native.game(),native.arena(),{{2,2,0,0,0},{}},input,*audio.session,state);
    SourceRecord receiver;
    source_record(services,receiver,301);
    SourceDelivery delivery{&services,&receiver};
    check(services.set_command_handler(receiver.object,adopt_target,&delivery),"install real field-adopting receiver");
    auto* raw_sender=services.object(302);
    check(raw_sender!=nullptr,"create unregistered native sender");
    const bool enqueued=services.send_command(receiver.object,26,raw_sender);
    check(!enqueued && services.failed(),"unregistered semantic sender must reject before source FIFO publication");
    services.erase(raw_sender);
    IsleGameObject* replacement=nullptr;
    if (enqueued) {
        // Expose the actual ABA consequence if admission ever regresses again.
        replacement=services.object(303);
        check(replacement && services.source_owner_register(replacement,{}),"register allocator replacement");
        check(services.process_commands(receiver.object),"deliver unexpected unsafe source command");
        check(receiver.source.interactionTarget!=replacement,
              "queued retired unregistered sender rebound to replacement semantic identity");
    }
    check(!receiver.source.interactionTarget &&
          services.source_owner_borrows(receiver.object).queued==0 &&
          services.source_owner_borrows(receiver.object).fields==0,
          "rejected source admission changed canonical fields or semantic credits");
    services.erase(receiver.object);
    check(services.source_owner_release(receiver.object),"release actual receiver after rejected source request");
    if (replacement) {
        services.erase(replacement);
        check(services.source_owner_release(replacement),"release unexpected replacement after receiver cancellation");
    }
}

void services_prepared_admission_and_native_visibility(const fs::path& parent) {
    namespace animation = isle::menu::animation;
    namespace model = isle::menu::model;
    Profile profile(parent);
    isle::game::State state(profile.path);
    AudioOwner audio_owner; auto audio = audio_owner.create();
    if (!state.initialize(1) || !audio) throw std::runtime_error("prepared services fixture");
    isle::game_input::Service input;
    sc::Storage native(1024*1024);
    check(native.create() == ISLE_GAME_OK,"create prepared Services native arena");
    sc::Services services(native.game(),native.arena(),{{1,1,0,0,0},{}},input,*audio.session,state);
    std::array<isle::menu::Model,1> sources;
    sources[0].render_type = isle::menu::RenderType::i_fogged;
    sources[0].nodes.resize(1);
    sources[0].nodes[0].scale = {1,1,1};
    sources[0].nodes[0].payloads.push_back({{},0,0,0x80005000});
    const std::array capacities{animation::slot_capacity(sources[0])};
    auto runtime = animation::Runtime::create({sources,{},{}},capacities,{},{});
    check(bool(runtime),"admit synthetic model for prepared publication"); if (!runtime) return;
    sc::Services::ObjectPreparation preparation;
    IsleSourceFactoryResources resources{};
    IsleGameCounts counts{};
    check(services.prepare_object(preparation) == ISLE_GAME_OK &&
          services.prepare_object(preparation) == ISLE_GAME_INVALID_STATE &&
          !services.failed() && bool(runtime.runtime->prepare_acquire(0,0)) &&
          isle_source_factory_prepare(native.game(),1,nullptr,0,&resources) == ISLE_GAME_OK &&
          isle_game_counts(native.game(),&counts) == ISLE_GAME_OK &&
          counts.objects == 0 && counts.processes == 0,
          "detached Services/Runtime/native admission exposes no object or callback");
    const auto acquired = runtime.runtime->acquire_prepared(0);
    IsleGameObject* object = nullptr;
    check(bool(acquired) && services.publish_object(preparation,resources,307,5,91,&object) == ISLE_GAME_OK &&
          object && services.cancel_object(preparation) == ISLE_GAME_INVALID_STATE &&
          !services.failed(),"consumption transfers the actual object, never unpublished cancellation ownership");
    if (!object || !acquired) {
        services.cancel_object(preparation);
        runtime.runtime->cancel_prepared(0);
        isle_source_factory_cancel(&resources);
        return;
    }
    IsleGameModel* attached = nullptr;
    std::array<IsleGameModelNodeInit,1> scratch{};
    check(bool(model::attach_source_model(native.game(),object,sources[0],runtime.runtime->model(acquired.handle),
          model::RootRecipe::source,scratch,&attached,&resources)) &&
          isle_source_factory_finish(&resources) == ISLE_GAME_OK && attached,
          "shared model recipe consumes reserved real native storage");
    Commands commands{&services};
    unsigned retiring = 0, joined = 0;
    const auto observer = [](IsleGameObject*, void* user) { ++*static_cast<unsigned*>(user); };
    check(services.set_command_handler(object,handler,&commands) &&
          services.set_lifecycle(object,{observer,nullptr,&retiring}) &&
          services.send_command(object,44) && isle_game_tick(native.game()) == ISLE_GAME_OK &&
          commands.count == 1 && commands.values[0] == 44,
          "published record owns the normal command FIFO and actual default native update");
    if (attached) {
        const std::array<model::KernelSlot,1> plans{{{capacities[0],0x1000,0x2000}}};
        model::BorrowedKernel kernel(native.game(),sources,{},plans,{0x3000,64});
        std::array<model::BorrowedBinding,1> bindings{{{0,runtime.runtime->model(acquired.handle),object,attached,
            model::PoseSource::native,model::RootRecipe::source,true,runtime.runtime.get()}}};
        std::array<std::array<model::Command,64>,4> lanes{};
        std::array<model::Command,16> pending{};
        std::array<std::size_t,4> written{};
        model::HierarchyBuffer output{{lanes[0],lanes[1],lanes[2],lanes[3]},written,pending};
        check(bool(runtime.runtime->set_object_flags(acquired.handle,1)) &&
              bool(kernel.stage(bindings)) && bool(kernel.encode(0,{},output)) && written[0] != 0 &&
              runtime.runtime->model(acquired.handle).object_flags == 1,
              "native-visible Source object emits hierarchy despite stale Runtime HIDDEN, without changing animation flags");
        written.fill(0);
        check(isle_game_object_set_flags(native.game(),object,1) == ISLE_GAME_OK &&
              bool(kernel.stage(bindings)) && bool(kernel.encode(0,{},output)) && written[0] == 0,
              "native HIDDEN suppresses actual hierarchy emission for native pose");
        check(isle_game_object_set_flags(native.game(),object,0) == ISLE_GAME_OK,"reveal actual native object");
        bindings[0].pose = model::PoseSource::animation;
        check(bool(kernel.stage(bindings)) && bool(kernel.encode(0,{},output)) && written[0] == 0,
              "animation pose retains its established Runtime HIDDEN gate after native reveal");
        bindings[0].pose = model::PoseSource::native;
        check(bool(kernel.stage(bindings)) && bool(kernel.encode(0,{},output)) && written[0] != 0,
              "native reveal resumes actual emission without animation flag synchronization");
    }
    check(services.source_owner_register(object,{}),"retain published source identity across actual retirement");
    services.erase(object);
    check(retiring == 1 && services.source_owner_joined(object) &&
          services.source_owner_collectable(object) && services.source_owner_release(object),
          "prepared record lifetime follows real retirement/join and explicit source collection");
    auto* replacement = services.object(308);
    check(replacement && services.set_lifecycle(replacement,{nullptr,observer,&joined}),
          "collected prepared record is reusable by ordinary object publication");
    services.erase(replacement);
    check(joined == 1 && !services.failed(),"ordinary reuse still receives exactly one actual join callback");
    check(bool(runtime.runtime->begin_retire(acquired.handle)) &&
          bool(runtime.runtime->release_retired(acquired.handle)),
          "actual native retirement ends prepared Runtime instance ownership");

    sc::Services::ObjectPreparation held, exhausted;
    check(services.prepare_object(held) == ISLE_GAME_OK,"hold last recycled Services record detached");
    isle_span remaining{};
    const auto bytes = native.arena().storage.size-native.arena().cursor;
    check(bytes && isle_arena_allocate(&native.arena(),bytes,1,&remaining) == ISLE_OK,
          "consume genuine remaining bookkeeping arena without rewinding live storage");
    check(services.prepare_object(exhausted) == ISLE_GAME_EXHAUSTED && !services.failed() &&
          isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 &&
          services.cancel_object(held) == ISLE_GAME_OK &&
          services.prepare_object(exhausted) == ISLE_GAME_OK,
          "recoverable record exhaustion preserves healthy scene and cancellation restores real reusable storage");
    services.fail("retained terminal fixture diagnostic");
    check(services.cancel_object(exhausted) == ISLE_GAME_OK &&
          services.prepare_object(held) == ISLE_GAME_INVALID_STATE &&
          std::string_view(services.error()) == "retained terminal fixture diagnostic",
          "cancellation after failure frees unpublished ownership without clearing or replacing scene error");
}

void services_restore_sprite_after_native_failure(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize failed-sprite restoration profile");
    if (!state.initialized()) return;
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    check(bool(audio),"initialize failed-sprite restoration audio owner");
    if (!audio) return;
    isle::game_input::Service input;
    IsleSprite prototype{};
    prototype.x = 1; prototype.y = 2; prototype.width = prototype.height = 1;
    prototype.scalex = prototype.scaley = 1;
    prototype.red = prototype.green = prototype.blue = prototype.alpha = 255;
    prototype.bmfmt = 4; prototype.bmsiz = 1; prototype.bmheight = prototype.bmHreal = 1;
    const auto authored_sprite = [&](std::uint8_t texel) {
        auto bytes = std::make_shared<isle::sprite::Bank>(17,0);
        (*bytes)[1] = 1; (*bytes)[3] = 1;
        (*bytes)[8] = 1; (*bytes)[11] = 16; (*bytes)[13] = 1;
        (*bytes)[16] = texel;
        const isle::sprite::BankOwner immutable = std::move(bytes);
        return isle::sprite::hydrate_bitmaps(immutable,0x01000000,prototype,0x01000000,1);
    };
    const auto canonical_asset = authored_sprite(213);
    const auto temporary_asset = authored_sprite(37);
    check(bool(canonical_asset) && bool(temporary_asset),"hydrate two distinct real sprite backings");
    if (!canonical_asset || !temporary_asset) return;
    const IsleSprite canonical = *canonical_asset.asset.view();
    IsleSprite temporary = *temporary_asset.asset.view();
    temporary.x = -31; temporary.y = 47;
    temporary.scalex = 1.5f; temporary.scaley = 0.75f;
    temporary.attr = ISLE_SP_SCALE | ISLE_SP_FRACPOS;
    temporary.red = 11; temporary.green = 22; temporary.blue = 33; temporary.alpha = 44;
    temporary.expx = 3; temporary.expy = -4; temporary.zdepth = 17;
    temporary.frac_s = 9; temporary.frac_t = 10;
    IsleSprite independent = temporary;
    independent.x = 51; independent.y = -63; independent.alpha = 97;
    const auto same_descriptor = [](const IsleSprite& actual, const IsleSprite& expected) {
        return actual.x == expected.x && actual.y == expected.y &&
            actual.width == expected.width && actual.height == expected.height &&
            actual.scalex == expected.scalex && actual.scaley == expected.scaley &&
            actual.expx == expected.expx && actual.expy == expected.expy &&
            actual.attr == expected.attr && actual.zdepth == expected.zdepth &&
            actual.red == expected.red && actual.green == expected.green &&
            actual.blue == expected.blue && actual.alpha == expected.alpha &&
            actual.startTLUT == expected.startTLUT && actual.nTLUT == expected.nTLUT &&
            actual.LUT == expected.LUT && actual.LUT_bytes == expected.LUT_bytes &&
            actual.istart == expected.istart && actual.istep == expected.istep &&
            actual.nbitmaps == expected.nbitmaps && actual.ndisplist == expected.ndisplist &&
            actual.bmheight == expected.bmheight && actual.bmHreal == expected.bmHreal &&
            actual.bmfmt == expected.bmfmt && actual.bmsiz == expected.bmsiz &&
            actual.bitmap == expected.bitmap && actual.frac_s == expected.frac_s && actual.frac_t == expected.frac_t;
    };
    const std::array bank{sc::SpriteResource{700,canonical_asset.asset},sc::SpriteResource{701,temporary_asset.asset}};
    sc::Storage native(1024*1024);
    check(native.create() == ISLE_GAME_OK,"create actual failed-sprite restoration arena");
    const auto native_matches = [&](IsleGameSprite* sprite, const IsleSprite& expected) {
        IsleSprite* actual = nullptr;
        return isle_game_sprite_view(native.game(),sprite,&actual) == ISLE_GAME_OK &&
            actual != nullptr && same_descriptor(*actual,expected);
    };
    sc::SpriteHandle target{}, other{};
    Lifecycle context{};
    context.game = native.game();
    std::string native_failure;
    {
        sc::Services services(native.game(),native.arena(),{{2,2,2,0,0},bank},input,*audio.session,state);
        target = services.sprite(700,30,6,40);
        other = services.sprite(701,30,7,41);
        check(target.sprite && other.sprite &&
              services.replace_sprite(target.sprite,1,temporary,17) &&
              services.replace_sprite(other.sprite,1,independent,19) &&
              canonical.bitmap != temporary.bitmap && canonical.bitmap[0].buf != temporary.bitmap[0].buf &&
              native_matches(target.sprite,temporary) && native_matches(other.sprite,independent),
              "registered target actually borrows a different descriptor/backing from its canonical resource");
        if (!target.sprite || !other.sprite || services.failed()) return;
        IsleGameCounts counts{};
        check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.processes == 0 &&
              !services.restore_sprite_after_failure(target.sprite,0,canonical) && !services.failed() &&
              native_matches(target.sprite,temporary),
              "joined-only restoration cannot overwrite a healthy registered sprite even with no processes");
        context.processes[0] = services.process(other.object,lifecycle_sleep,&context);
        check(context.processes[0] && services.tick() == ISLE_GAME_OK && context.started == 1 &&
              engine_process_waiting(context.processes[0]),
              "park a real continuation on the independent sprite owner");
        context.processes[1] = services.process(target.object,lifecycle_fault,&context,ISLE_GAME_SYNCHRONOUS,0);
        check(context.processes[1] && services.tick() == ISLE_GAME_EXECUTION_FAILURE && services.failed() &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.processes == 2 &&
              engine_process_alive(context.processes[1]) && engine_process_waiting(context.processes[0]) &&
              context.continued == 0,
              "genuine synchronous wait failure latches Services while both native processes remain owned");
        native_failure = isle_game_error(native.game());
        check(!native_failure.empty() && native_failure == services.error(),
              "Services retains the original native traversal fault, not an invented cleanup failure");
        services.end_process(context.processes[1]);
        check(engine_process_joined(context.processes[1]) && engine_object_process_count(target.object) == 0 &&
              engine_process_waiting(context.processes[0]) &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.processes == 1 &&
              !services.restore_sprite_after_failure(target.sprite,0,canonical) &&
              native_matches(target.sprite,temporary) && native_matches(other.sprite,independent),
              "restoration rejects without mutation while another owner's actual continuation is still parked");
        services.end_process(context.processes[0]);
        check(engine_process_joined(context.processes[0]) && engine_process_joined(context.processes[1]) &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.processes == 0 &&
              counts.objects == 2 && counts.sprites == 2 &&
              engine_object_alive(target.object) && engine_object_alive(other.object),
              "process-only joins leave both actual native sprite owners and the restoration target alive");
        check(services.restore_sprite_after_failure(target.sprite,0,canonical) &&
              native_matches(target.sprite,canonical) && native_matches(other.sprite,independent),
              "failed joined restoration replaces the actual native descriptor without touching another sprite");
        IsleSprite* restored = nullptr;
        check(isle_game_sprite_view(native.game(),target.sprite,&restored) == ISLE_GAME_OK && restored &&
              restored->bitmap == canonical.bitmap && restored->bitmap[0].buf == canonical.bitmap[0].buf &&
              restored->bitmap[0].byte_count == 1 && restored->bitmap[0].buf[0] == 213 &&
              temporary.bitmap[0].buf[0] == 37,
              "native restoration returns to the real canonical texel backing, not the temporary borrowed bank");
        check(services.failed() && native_failure == services.error() &&
              isle_game_status(native.game()) == ISLE_GAME_EXECUTION_FAILURE &&
              native_failure == isle_game_error(native.game()) && context.continued == 0,
              "rejection, actual process joins and successful restoration preserve both original sticky faults");
    }
    IsleGameCounts counts{};
    check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.objects == 0 &&
          counts.sprites == 0 && counts.processes == 0 && !engine_object_alive(target.object) &&
          !engine_object_alive(other.object) && engine_process_joined(context.processes[0]) &&
          engine_process_joined(context.processes[1]) && context.continued == 0 &&
          isle_game_status(native.game()) == ISLE_GAME_EXECUTION_FAILURE &&
          native_failure == isle_game_error(native.game()),
          "faulted Services destruction actually joins both native sprite owners without resuming abandoned work");
}

void services_sprite_hierarchy(const fs::path& parent) {
    Profile profile(parent);
    isle::game::State state(profile.path);
    check(state.initialize(1),"initialize persistent hierarchy fixture");
    if (!state.initialized()) return;
    AudioOwner audio_owner;
    auto audio = audio_owner.create();
    check(bool(audio),"initialize hierarchy fixture audio owner");
    if (!audio) return;
    isle::game_input::Service input;
    // One genuine authored I8 texel and its BE Bitmap descriptor. Identity
    // overloads use the same immutable capability as ordinary scene sprites.
    auto bytes = std::make_shared<isle::sprite::Bank>(17,0);
    (*bytes)[1] = 1; (*bytes)[3] = 1;
    (*bytes)[8] = 1; (*bytes)[11] = 16; (*bytes)[13] = 1;
    (*bytes)[16] = 213;
    IsleSprite initial{};
    initial.x = 1; initial.y = 2; initial.width = initial.height = 1;
    initial.scalex = initial.scaley = 1;
    initial.red = initial.green = initial.blue = initial.alpha = 255;
    initial.bmfmt = 4; initial.bmsiz = 1; initial.bmheight = initial.bmHreal = 1;
    const isle::sprite::BankOwner immutable = std::move(bytes);
    auto hydrated = isle::sprite::hydrate_bitmaps(immutable,0x01000000,initial,0x01000000,1);
    check(bool(hydrated),"hydrate bounded hierarchy resource and real bitmap bytes");
    if (!hydrated) return;
    const std::array bank{sc::SpriteResource{700,hydrated.asset}};
    initial = *hydrated.asset.view();
    sc::Storage native(1024*1024);
    check(native.create() == ISLE_GAME_OK,"create actual native hierarchy arena");
    {
        sc::Services services(native.game(),native.arena(),{{2,0,13,0,0},bank},input,*audio.session,state);
        auto root = services.sprite(700,30,6);
        auto* other = services.object(32);
        check(root.sprite && other && services.set_render(other,{30,5,0x12345678}),
              "publish actual native sprite owners with distinct render metadata");
        if (!root.sprite || !other) return;
        IsleSprite root_local = initial;
        root_local.x = 32760; root_local.y = -32760;
        root_local.red = 128; root_local.green = 129; root_local.blue = 130; root_local.alpha = 131;
        root_local.attr = ISLE_SP_SCALE | ISLE_SP_FRACPOS;
        root_local.scalex = 1.5f; root_local.scaley = 0.75f;
        root_local.expx = 3; root_local.expy = -4; root_local.zdepth = 17;
        root_local.frac_s = 9; root_local.frac_t = 10;
        check(services.replace_sprite(root.sprite,100,root_local,1),"bind explicit root producer resource and generation");
        auto* tail = services.append_sprite(root.object,109,initial,10);
        IsleSprite child_local = initial;
        child_local.x = 20; child_local.y = -20;
        child_local.red = 127; child_local.green = 128; child_local.blue = 129; child_local.alpha = 130;
        auto* child = services.append_sprite_child(root.sprite,101,child_local,2);
        IsleSprite grand_local = initial;
        grand_local.x = -20; grand_local.y = 20;
        grand_local.red = 201; grand_local.green = 202; grand_local.blue = 203; grand_local.alpha = 204;
        auto* grand = services.append_sprite_child(child,102,grand_local,3);
        IsleSprite excluded_local = initial;
        excluded_local.x = -3; excluded_local.y = 4; excluded_local.attr = 0x4000;
        excluded_local.red = 11; excluded_local.green = 22; excluded_local.blue = 33; excluded_local.alpha = 44;
        auto* excluded = services.append_sprite_child(root.sprite,105,excluded_local,6);
        IsleSprite descendant_local = initial;
        descendant_local.x = 8; descendant_local.y = -10;
        descendant_local.red = 200; descendant_local.green = 190; descendant_local.blue = 180; descendant_local.alpha = 170;
        auto* descendant = services.append_sprite_child(excluded,106,descendant_local,7);
        auto* middle1 = services.add_sprite_sibling(child,103,initial,4);
        auto* middle2 = services.add_sprite_sibling(child,104,initial,5);
        IsleSprite hidden_local = initial; hidden_local.attr = ISLE_SP_HIDDEN;
        auto* hidden = services.append_sprite_child(root.sprite,107,hidden_local,8);
        auto* hidden_child = services.append_sprite_child(hidden,108,initial,9);
        auto* inserted = services.add_sprite_sibling(root.sprite,700);
        auto* inserted_child = services.append_sprite_child(inserted,700);
        auto* other_sprite = services.append_sprite(other,110,initial,11);
        check(tail && child && grand && excluded && descendant && middle1 && middle2 &&
              hidden && hidden_child && inserted && inserted_child && other_sprite && !services.failed(),
              "root and child sibling insertion retain one flat actual attachment per semantic node");
        if (services.failed()) return;
        const std::array handles{root.sprite,tail,child,grand,excluded,descendant,middle1,middle2,
                                 hidden,hidden_child,inserted,inserted_child,other_sprite};
        std::array<IsleSprite,13> locals{};
        for (std::size_t i = 0; i < handles.size(); ++i) locals[i] = *services.view(handles[i]);
        IsleGameSprite* native_root = nullptr;
        IsleGameCounts counts{};
        check(isle_game_object_sprite(native.game(),root.object,&native_root) == ISLE_GAME_OK &&
              native_root == root.sprite && isle_game_counts(native.game(),&counts) == ISLE_GAME_OK &&
              counts.sprites == 13 && services.sprite_count() == 13,
              "semantic links do not replace native root ownership or allocate duplicate native sprites");
        std::array<sc::SpriteDraw,13> draws{};
        std::size_t written = 0;
        check(services.sprite_draws(draws,written) && written == 11,
              "native hierarchy preparation prunes the hidden parent and its otherwise-visible child");
        const std::array<std::size_t,11> expected{100,101,102,104,103,105,106,0,0,109,110};
        bool ordered = written == expected.size();
        for (std::size_t i = 0; i < written && i < expected.size(); ++i) ordered &= draws[i].draw.resource == expected[i];
        check(ordered,"consumer draw order is depth-first with immediate-after siblings and appended children");
        check(draws[0].object == root.object && draws[9].object == root.object &&
              draws[0].render.link == 30 && draws[0].render.priority == 6 &&
              draws[0].render.camera_tag == 0xffffffffu && draws[10].object == other &&
              draws[10].render.camera_tag == 0x12345678 && draws[6].draw.generation == 7,
              "hierarchy preparation preserves actual native owner, render metadata and dynamic generation");
        const auto& composed_child = *draws[1].draw.view;
        const auto& composed_grand = *draws[2].draw.view;
        check(composed_child.x == -32756 && composed_child.y == 32756 &&
              composed_child.red == 63 && composed_child.green == 64 &&
              composed_child.blue == 65 && composed_child.alpha == 66 &&
              composed_grand.x == 32760 && composed_grand.y == -32760 &&
              composed_grand.red == 49 && composed_grand.green == 50 &&
              composed_grand.blue == 51 && composed_grand.alpha == 52,
              "each nesting level assigns signed-16 position and floors RGBA before descendant inheritance");
        const auto& composed_excluded = *draws[5].draw.view;
        const auto& composed_descendant = *draws[6].draw.view;
        check(composed_excluded.x == 32757 && composed_excluded.y == -32756 &&
              composed_excluded.red == 11 && composed_excluded.green == 22 &&
              composed_excluded.blue == 33 && composed_excluded.alpha == 44 &&
              composed_descendant.x == 32765 && composed_descendant.y == -32766 &&
              composed_descendant.red == 8 && composed_descendant.green == 16 &&
              composed_descendant.blue == 23 && composed_descendant.alpha == 29 &&
              draws[8].draw.view->x == 2 && draws[8].draw.view->y == 4,
              "0x4000 excludes only inherited RGBA and descendants inherit the actual excluded parent's channels");
        bool unchanged = true;
        for (std::size_t i = 0; i < handles.size(); ++i) {
            const auto& actual = *services.view(handles[i]);
            const auto& before = locals[i];
            unchanged &= actual.x == before.x && actual.y == before.y &&
                actual.red == before.red && actual.green == before.green &&
                actual.blue == before.blue && actual.alpha == before.alpha &&
                actual.attr == before.attr && actual.scalex == before.scalex && actual.scaley == before.scaley &&
                actual.expx == before.expx && actual.expy == before.expy && actual.zdepth == before.zdepth &&
                actual.frac_s == before.frac_s && actual.frac_t == before.frac_t &&
                actual.bitmap == before.bitmap && actual.LUT == before.LUT;
        }
        check(unchanged && draws[0].draw.view != services.view(root.sprite) &&
              draws[0].draw.view->bitmap == initial.bitmap && draws[0].draw.view->scalex == 1.5f,
              "prepared hierarchy snapshots retain all noncomposed state without mutating any native local descriptor");
        const auto* retained = draws[1].draw.view;
        services.view(child)->x = 99;
        services.view(child)->red = 1;
        check(retained->x == -32756 && retained->red == 63,
              "borrowed prepared descriptors stay stable while native local state changes");
        // End the CPU draw-view borrow before the next preparation.
        *services.view(child) = child_local;
        std::array<isle::sprite::Draw,13> plain{};
        check(services.sprite_draws(plain,written) && written == 11 &&
              plain[1].view == retained && plain[1].view->x == -32756 &&
              plain[1].generation == 2 && plain[6].resource == 106,
              "both consumer APIs use the same stable-capacity prepared hierarchy records");
        services.view(hidden)->attr &= static_cast<std::uint16_t>(~ISLE_SP_HIDDEN);
        check(services.sprite_draws(plain,written) && written == 13 &&
              plain[7].resource == 107 && plain[8].resource == 108 &&
              plain[8].view->x == 32762 && plain[8].view->y == -32756,
              "unhiding a parent restores its subtree in place with newly composed descendant offsets");
        check(services.remove_sprites(root.object) && services.sprite_count() == 1 &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.sprites == 1 &&
              services.sprite_draws(plain,written) && written == 1 && plain[0].resource == 110,
              "remove_sprites removes every actual flat attachment, not only semantic roots");
        auto* reused = services.append_sprite(root.object,120,initial,12);
        auto* reused_child = services.append_sprite_child(reused,121,initial,13);
        auto* reused_sibling = services.add_sprite_sibling(reused,122,initial,14);
        check(reused && reused_child && reused_sibling && services.sprite_draws(plain,written) &&
              written == 4 && plain[0].resource == 120 && plain[1].resource == 121 &&
              plain[2].resource == 122 && plain[3].resource == 110 && plain[1].view->x == 2 &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.sprites == 4,
              "native allocation reuse has no stale parent, children or sibling links");
        services.erase(root.object);
        auto* replacement = services.object(33);
        auto* replacement_sprite = services.append_sprite(replacement,130,initial,15);
        check(replacement_sprite && services.set_render(replacement,{30,6,0xabcdef01}) &&
              services.sprite_draws(draws,written) && written == 2 && draws[0].draw.resource == 130 &&
              draws[0].draw.view->x == 1 && draws[0].render.camera_tag == 0xabcdef01 &&
              isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.sprites == 2,
              "actual whole-object join clears hierarchy before native object and sprite allocation reuse");
    }
    IsleGameCounts counts{};
    check(isle_game_counts(native.game(),&counts) == ISLE_GAME_OK && counts.sprites == 0 && counts.objects == 0,
          "hierarchy owner destruction leaves no actual native attachment alive");
    {
        sc::Services services(native.game(),native.arena(),{{1,0,2,0,0},bank},input,*audio.session,state);
        const auto root=services.sprite(700);
        auto* child=services.append_sprite_child(root.sprite,700);
        check(root.sprite && child,"create actual renderable hierarchy exclusion case");
        if (!root.sprite || !child) return;
        auto* root_view=services.view(root.sprite);
        root_view->x=2;root_view->y=3;
        root_view->red=root_view->green=root_view->blue=root_view->alpha=128;
        auto* child_view=services.view(child);
        child_view->x=4;child_view->y=5;child_view->attr|=0x4000;
        child_view->red=64;child_view->green=128;child_view->blue=192;child_view->alpha=224;
        std::array<isle::sprite::Draw,2> output{};
        std::size_t written=0;
        check(services.sprite_draws(output,written) && written==2,"compose actual sprites for the native packet producer");
        const std::array<const IsleSprite*,1> roots{hydrated.asset.view()};
        const std::array<isle::sprite::BankMapping,1> mapping{{{immutable,0}}};
        isle::sprite::Producer producer(roots,mapping);
        std::vector<std::uint32_t> ram((8u<<20)/4);
        constexpr isle::sprite::RamRange commands{0x1000,0x1000};
        const std::array reservations{commands};
        producer.install(ram,1,reservations);
        const auto list=producer.prepare(ram,1,std::span(output).first(written),{},commands);
        bool excluded_color=false;
        for(std::size_t i=0;i+1<list.words;i+=2)
            excluded_color|=ram[list.address/4+i]==0xfa000000u && ram[list.address/4+i+1]==0x4080c0e0u;
        check(list.rectangles==2 && excluded_color && child_view->x==4 && child_view->y==5 &&
            (child_view->attr&0x4000) && output[1].view->x==6 && output[1].view->y==8,
            "hierarchy exclusion reaches real sprite packets without losing local state or inherited position");
    }
    check(native.destroy() == ISLE_GAME_OK,"retire positive hierarchy engine before creating another authoritative world");
    for (int trial = 0; trial != 24; ++trial) {
        const int mode = trial / 2;
        const bool sibling = (trial & 1) != 0;
        sc::Storage storage(1024*1024);
        check(storage.create() == ISLE_GAME_OK,"create actual hierarchy rejection arena");
        sc::Services services(storage.game(),storage.arena(),{{2,0,2,0,0},bank},input,*audio.session,state);
        auto root = services.sprite(700);
        auto* child = services.append_sprite_child(root.sprite,701,initial,1);
        std::array<sc::SpriteDraw,2> draws{};
        std::size_t written = 0;
        check(root.sprite && child && services.sprite_draws(draws,written) && written == 2,
              "prepare genuine native hierarchy before rejected operation");
        const auto* retained = draws[0].draw.view;
        IsleGameObject* unregistered = nullptr;
        IsleGameSprite* target = root.sprite;
        std::unique_ptr<sc::Services> foreign_services;
        if (mode == 0) {
            target = nullptr;
        } else if (mode == 1 || mode == 10) {
            check(isle_game_add_object(storage.game(),55,0,0,nullptr,nullptr,&unregistered) == ISLE_GAME_OK &&
                  isle_game_add_sprite(storage.game(),unregistered,&initial,&target) == ISLE_GAME_OK,
                  "create same-engine native attachment outside Services registration");
        } else if (mode == 2) {
            auto* foreign_game = storage.game();
            auto* foreign_arena = &storage.arena();
            foreign_services = std::make_unique<sc::Services>(
                foreign_game,*foreign_arena,sc::ResourceView{{1,0,1,0,0},bank},input,*audio.session,state);
            target = foreign_services->sprite(700).sprite;
            check(target != nullptr,"create registered sprite belonging to a different Services owner");
        } else if (mode == 4) {
            check(services.remove_sprites(root.object),"actually remove parent before stale-parent rejection");
        } else if (mode == 5 || mode == 11) {
            if (mode == 11)
                check(services.source_owner_register(root.object,{}),"retain real source owner identity through native join");
            services.erase(root.object);
        } else if (mode == 8 || mode == 9) {
            services.view(root.sprite)->x = 99;
            if (mode == 9)
                check(isle_game_remove_sprite(storage.game(),child) == ISLE_GAME_OK,
                      "invalidate a later actual attachment to exercise complete draw preflight");
        }
        IsleGameCounts before{}, after{};
        check(isle_game_counts(storage.game(),&before) == ISLE_GAME_OK,"read native counts before rejected hierarchy operation");
        draws[0].draw.resource = 999;
        draws[0].object = nullptr;
        written = 99;
        if (mode == 6) {
            check(services.add_sprite_sibling(target,0xffffffffu) == nullptr,
                  "unknown sibling resource cannot publish a native attachment");
        } else if (mode == 7) {
            check(services.append_sprite_child(target,0xffffffffu) == nullptr,
                  "unknown child resource cannot publish a native attachment");
        } else if (mode == 8 || mode == 9) {
            const auto output = mode == 8 ? std::span(draws).first(1) : std::span(draws);
            check(!services.sprite_draws(output,written) && written == 0 &&
                  draws[0].draw.resource == 999 && draws[0].object == nullptr &&
                  retained->x == initial.x && retained->red == initial.red,
                  "capacity and later-native-borrow rejection preserve all outputs and previous prepared snapshots");
        } else if (mode == 10) {
            check(services.append_sprite(unregistered,702,initial,2) == nullptr,
                  "explicit root attachment rejects same-engine unregistered owners");
        } else if (mode == 3) {
            IsleGameSprite* rejected = root.sprite;
            std::thread foreign([&] {
                rejected = sibling ? services.add_sprite_sibling(target,703,initial,3) :
                                     services.append_sprite_child(target,702,initial,2);
            });
            foreign.join();
            check(rejected == nullptr,"foreign thread cannot attach a child or sibling to the authoritative world");
        } else {
            auto* rejected = sibling ? services.add_sprite_sibling(target,703,initial,3) :
                                       services.append_sprite_child(target,702,initial,2);
            check(rejected == nullptr,
                  "null, unregistered, foreign and actually-dead parents reject without a flat-child fallback");
        }
        check(services.failed() && isle_game_counts(storage.game(),&after) == ISLE_GAME_OK &&
              before.sprites == after.sprites && before.objects == after.objects,
              "rejected hierarchy mutation retains native state and sets the existing sticky Services diagnostic");
        if (unregistered != nullptr)
            check(isle_game_delete_object(storage.game(),unregistered) == ISLE_GAME_OK,
                  "retire actual fixture-owned unregistered object and its attachment");
    }
}

} // namespace
int main(int argc, char** argv) {
    try {
        if (argc > 2) throw std::runtime_error("usage: scene-services-tests [existing-owned-parent-directory]");
        services_preserve_state_and_source_metadata(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_lifecycle_composes_delete_paths(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_secondary_lifecycle_preserves_owner(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_source_owners(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_reject_unregistered_sender(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_prepared_admission_and_native_visibility(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_restore_sprite_after_native_failure(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
        services_sprite_hierarchy(argc == 2 ? fs::absolute(argv[1]) : fs::temp_directory_path());
    } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return EXIT_FAILURE; }
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
