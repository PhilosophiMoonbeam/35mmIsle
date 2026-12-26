// Opt-in ROM-backed NativeHost component regressions, not a Manager route
// or an earned-progress, course-completion, display/device or Windows proof.
#include "cave_scene.hpp"
#include "tunnel_scene.hpp"
#include "application_manager.hpp"
#include "application_photos.hpp"
#include "beach_music.hpp"
#include "menu_resources.hpp"
#include "player_root.hpp"
#include "player_ui.hpp"
#include "scene_services.hpp"
#include "player_source_fixture.h"
#include "actual_audio_driver.hpp"
#include "audio_fixture.hpp"
#include "rainbow_lifecycle.hpp"
#include "river_scene.hpp"
#include "valley_scene.hpp"
#include "volcano_scene.hpp"
#include "player_photo.hpp"
#include "player_render_source.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

namespace {
using namespace isle;
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void native(IsleGameResult result,const char* message) { require(result==ISLE_GAME_OK,message); }
void audio_ok(audio::Error result,const char* message) { require(result==audio::Error::none,message); }
struct PhotoFault {
    static inline bool pending=false;
    static void render(IslePlayerSource* source,IsleGameObject* object) {
        auto* photo=static_cast<player::Photo*>(source->photo->owner);
        if (!pending && photo && !photo->quiescent()) {
            pending=true;
            // A real out-of-range native command lane fails the retained
            // Renderer while the preceding main camera owns a Photo ticket.
            // invoke_callback's nested C source_call fence encloses this
            // trivial callback. The returning backend has unwound all owners
            // before checked() transfers to that fence.
            isle_player_render_pipe_sync(source,4);
        }
        auto* camera=isle_player_render_object_camera(source,object);
        isle_player_render_camera_init(source,0,camera,0);
        isle_player_render_camera_post(source,camera);
    }
};
template<class AudioStep>
void rainbow_photo_failure(const rom::Snapshot& snapshot,application::Manager& manager,
        game::State& state,game_input::Service& input,game_audio::Session& audio,
        host::GtlClock& clock,application::Photos& photos,world::ModuleState& module,AudioStep& audio_step) {
    auto made=rainbow::Lifecycle::create(snapshot,manager,state,input,audio,clock,photos,module,0,true);
    require(bool(made),made.message.data());
    auto& entry=*made.lifecycle;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Rainbow failure entry omitted actual setup");
    native(entry.initialize_scene(),entry.message());
    auto* source=entry.source().player;
    require(source && source->photo && source->photo->owner,"Rainbow omitted actual Photo owner");
    native(isle_player_photo_native_detector_enabled(source->photo,1),"Rainbow detector enable failed");
    IslePlayerRenderCameraSpec camera{};
    camera.id=0x7005100;camera.link=0;camera.camera_priority=0;
    camera.render=PhotoFault::render;camera.camera_tag=-1;
    IsleGameObject* object=nullptr;
    native(isle_player_render_backend_create_camera(source,&camera,&object),"Rainbow fault camera creation failed");
    for (unsigned update=1;update<=120 && !PhotoFault::pending;++update) {
        native(entry.update(update),entry.message());
        audio_step();
        (void)entry.draw();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (entry.graphics_busy() && std::chrono::steady_clock::now()<deadline) {
            (void)entry.poll();std::this_thread::yield();
        }
        require(!entry.graphics_busy(),"Rainbow fault GPU join exceeded finite bound");
        if (!PhotoFault::pending && entry.completed_frame()) native(entry.release_completed(),entry.message());
    }
    const auto error=entry.error();
    const std::string diagnostic=entry.message();
    require(PhotoFault::pending &&
        error!=ISLE_GAME_OK && entry.status()==rainbow::LifecycleStatus::failed &&
        !diagnostic.empty() && !entry.result(),"Rainbow did not retain actual pending-Photo renderer failure");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    bool joined=false;
    do {
        (void)entry.cancel();(void)entry.poll();joined=entry.retire_scene();
        if (!joined) std::this_thread::yield();
    } while (!joined && std::chrono::steady_clock::now()<deadline);
    require(joined && entry.actors_source().phase==ISLE_RAINBOW_ACTOR_DETACHED &&
        !entry.source().player && !photos.source().owner && !entry.graphics_busy() &&
        !entry.completed_frame() && entry.error()==error && diagnostic==entry.message() &&
        !entry.result(),"Rainbow failed Photo FIFO/native borrower retirement or healed first error");
    native(entry.retire(),"Rainbow failed entry retirement rejected");
    require(entry.status()==rainbow::LifecycleStatus::retired && entry.error()==error &&
        diagnostic==entry.message() && !entry.result(),"Rainbow final retirement replaced its error");
    std::cout<<"Rainbow_actual_pending_Photo_renderer_failure=passed PhotoScene_FIFO_drain_native_join=passed"
        <<" renderer_error="<<error<<" first_error="<<diagnostic<<'\n';
}
constexpr unsigned cave_cue = 13;
enum class Mode {
    tunnel_failure, rainbow_failure, cave_player_reverb, tunnel_cancel, rainbow_cancel,
    valley_prehost_cancel, valley_intro_skip, cave_intro_skip, volcano_intro_skip, river_intro_skip,
    valley_intro_no_slot, cave_intro_no_slot, rainbow_intro_no_slot, beach_movement_no_slot, beach_movement_reuse,
    tunnel_intro_reuse, river_intro_reuse, rainbow_intro_reuse, rainbow_intro_late_reuse,
    volcano_intro_reuse, cave_intro_reuse, cave_intro_late_reuse, valley_intro_reuse,
    cave_movement_volume, cave_movement_stop, valley_movement_volume, valley_movement_stop,
    cave_ending_reuse, tunnel_ending_reuse, tunnel_movement_volume, tunnel_movement_stop,
    volcano_movement_volume, volcano_movement_stop, volcano_ending_reuse, tunnel_cutscene_reuse,
    river_ending_reuse, valley_ending_reuse, river_cutscene_reuse, valley_cutscene_reuse, rainbow_ending_reuse,
    dash_release_reuse, dash_forced_reuse
};

void valley_prehost_cancel(const rom::Snapshot& snapshot,application::Manager& manager,
        game::State& state,game_input::Service& input,game_audio::Session& audio,
        host::GtlClock& clock,application::Photos& photos,world::ModuleState& module) {
    for (bool entry_failure : {false,true}) {
        auto made=valley::Lifecycle::create(snapshot,manager,state,input,audio,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        auto& entry=*made.lifecycle;
        if (entry_failure) clock.request_stop();
        const auto resumed=entry.resume();
        require(entry_failure ? resumed != ISLE_GAME_OK && entry.status()==course::LifecycleStatus::failed
                              : resumed == ISLE_GAME_OK && entry.pending_setup(),
            "Valley did not reach the requested failure or pending scene boundary");
        const auto error=entry.error();
        const std::string first_error=entry.message();
        require(!entry.native_host() && !entry.retire_scene(),
            "Valley acknowledged scene retirement before cancellation");
        native(entry.cancel(),"Valley pre-host entry cancellation failed");
        require(entry.entry_joined() && entry.retire_scene() &&
            !entry.scene_join_receipt().joined() && !entry.result() && !photos.source().owner,
            "Valley could not advance shutdown after joining the entry without a NativeHost");
        native(entry.retire(),"Valley pre-host lifecycle did not retire after the scene gate");
        require(entry.status()==course::LifecycleStatus::retired && entry.error()==error &&
            first_error==entry.message() && !entry.result(),
            "Valley cancellation replaced its first error or acknowledged a course result");
    }
    std::cout<<"Valley_prehost_pending_and_failed=passed entry_joined_without_scene=passed\n";
}

constexpr unsigned occupying_sound=14; // An indefinitely looped SFX, not a BGM cue.

template<class AudioStep>
void settle_audio(AudioStep& step) {
    for (unsigned i=0;i<12;++i) step();
}
template<class AudioStep>
std::array<int,2> capture_peaks(const private_audio::Capture& capture,AudioStep& step) {
    settle_audio(step);
    const auto begin=capture.used;
    settle_audio(step);
    require(capture.used>begin,"PCM witness did not receive audio");
    std::array<int,2> peaks{};
    for (auto i=begin;i<capture.used;++i) peaks[i%2]=std::max(peaks[i%2],std::abs(int(capture.samples[i])));
    return peaks;
}
template<class AudioStep>
int capture_peak(const private_audio::Capture& capture,AudioStep& step) {
    const auto peaks=capture_peaks(capture,step);
    return std::max(peaks[0],peaks[1]);
}

void fill_intro_slots(game_audio::Session& audio,unsigned cue) {
    std::array<bool,game_audio::sound_slots> occupied{};
    for (std::size_t i=0;i<occupied.size();++i) {
        int slot=-1;
        audio_ok(audio.play_sound(occupying_sound,{},slot),"Could not start the looping SFX");
        const auto index=static_cast<std::size_t>(slot);
        require(index<occupied.size() && !occupied[index],"SFX did not occupy a distinct public GAME slot");
        occupied[index]=true;
    }
    int declined=0;
    audio_ok(audio.play_sound(cue,{},declined),"Saturated public request was not ordinary");
    require(declined==-1,"Higher priority SFX did not saturate the requested intro cue");
}
bool intro_slots_intact(const game_audio::Session& audio) {
    for (unsigned i=0;i<game_audio::sound_slots;++i)
        if (audio.playing_sound(i)!=occupying_sound) return false;
    return true;
}

template<class AudioStep>
void beach_movement(const rom::Snapshot& snapshot,game::State& state,game_input::Service& input,
        game_audio::Session& audio,private_audio::Capture& capture,AudioStep& audio_step,bool pressure) {
    player::UiResources ui(snapshot);
    scene::Storage storage(4*1024*1024);
    native(storage.create(),"Beach movement storage creation failed");
    {
        scene::Services services(storage.game(),storage.arena(),{{8,16,32,3,4},ui.resources()},input,audio,state);
        beach::Music music(services,snapshot);
        const auto unexpected=[](void*,int32_t) { return ISLE_GAME_INVALID_STATE; };
        player::Root root(services,ui,{0,unexpected,nullptr,unexpected,nullptr});
        // Release the actual borrowed source even if the old callback faults.
        struct Join {
            player::Root& root;
            beach::Music& music;
            ~Join() { root.deactivate(); music.detach(); }
        } join{root,music};
        native(music.bind(root.source()),"Beach movement canonical binding failed");
        const auto update=[&](unsigned block,float part) {
            native(music.update(block,part),"Beach movement cue faulted the original callback");
        };
        const auto peak=[&] { return capture_peak(capture,audio_step); };
        if (pressure) {
            fill_intro_slots(audio,0x2b);
            std::array<std::uint64_t,game_audio::sound_slots> prior{};
            for (unsigned i=0;i<prior.size();++i) prior[i]=audio.sound_request_serial(i);
            update(0,0); update(0,.1f); update(1,.875f); update(2,0);
            update(3,.25f); update(3,.4f); update(3,.9f); update(4,0);
            update(4,.125f); update(4,.2f); update(4,.5f); update(4,.7f);
            update(6,.75f); update(7,0);
            require(music.source().D_beach_802CC0D0==4,"Beach ambient fade crossed its strict boundary early");
            update(7,.1f);
            const auto& source=music.source();
            require(source.D_beach_802CC0D0==5 && source.D_beach_802CC0D4==3 && source.D_beach_802CC0D8==4 &&
                root.source().LevelBGMSongID==0,"Beach movement did not finish its authored transitions under pressure");
            for (unsigned i=0;i<prior.size();++i)
                require(prior[i] && audio.sound_request_serial(i)==prior[i],
                    "Declined Beach ambience disturbed a different live sound");
        } else {
            update(0,0); update(0,.1f);
            audio_ok(audio.stop_song(0),"Could not isolate Beach ambience from the sequence");
            require(audio.playing_sound(0)==0x2b && audio.playing_sound(1)==0x2b && audio.playing_sound(2)==0x2d,
                "Beach movement did not start the actual independent ambience cues");
            audio_ok(audio.stop_sound(0),"Could not retire one authored ambience before exact reuse");
            audio_ok(audio.stop_sound(1),"Could not silence the second original ambience");
            audio_ok(audio.stop_sound(2),"Could not silence the third original ambience");
            int slot=-1;
            audio_ok(audio.play_sound(occupying_sound,{0,127,0,1},slot),"Could not start the silent looping replacement");
            require(slot==0,"Beach fade replacement did not occupy the original slot");
            require(peak()==0,"Initially silent Beach replacement was not isolated");
            update(2,0);
            require(peak()==0,"Retired Beach ambience fade changed the replacement's actual PCM");
            audio_ok(audio.sound_volume(slot,0x6000),"Could not raise the replacement's own volume");
            require(peak()>0,"Beach replacement was not an audible looping voice under its own volume control");
            audio_ok(audio.stop_sounds(),"Could not retire the volume witness before testing the authored Stop");
            settle_audio(audio_step); // The bound descriptor keeps slot zero reserved until retirement.

            update(3,.9f); update(4,.2f);
            require(audio.playing_sound(0)==0x22,"Beach movement did not start the actual transient cue");
            const auto original=audio.sound_request_serial(0);
            audio_ok(audio.stop_sound(0),"Could not retire the transient before exact reuse");
            audio_ok(audio.play_sound(0x22,{},slot),"Could not start the same-sample replacement");
            const auto replacement=audio.sound_request_serial(0);
            require(slot==0 && replacement && replacement!=original,"Beach Stop fixture did not replace the exact request");
            update(4,.7f);
            require(audio.playing_sound(0)==0x22 && audio.sound_request_serial(0)==replacement,
                "Retired Beach transient stopped the same-sample replacement");
        }
        require(!services.failed(),"Beach movement latched a native service fault");
    }
    native(storage.destroy(),"Beach movement storage retirement failed");
    std::cout<<"Beach_movement_request_ownership=passed case="<<(pressure?"full_slot_pressure":"actual_PCM_and_same_sample_reuse")<<'\n';
}

template<class AudioStep>
void rainbow_intro_slot_pressure(const rom::Snapshot& snapshot,application::Manager& manager,
        game::State& state,game_input::Service& input,game_audio::Session& audio,
        host::GtlClock& clock,application::Photos& photos,world::ModuleState& module,AudioStep& audio_step) {
    auto made=rainbow::Lifecycle::create(snapshot,manager,state,input,audio,clock,photos,module,0,true);
    require(bool(made),made.message.data());
    auto& entry=*made.lifecycle;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Rainbow slot-pressure entry omitted actual setup");
    native(entry.initialize_scene(),entry.message());
    IsleGameResult updated=ISLE_GAME_OK;
    std::array<std::uint64_t,game_audio::sound_slots> occupants{};
    for (unsigned tick=1;tick<=185 && updated==ISLE_GAME_OK;++tick) {
        if (tick==35) audio_ok(audio.stop_sounds(),"Rainbow could not prepare the ten occupied slots");
        if (tick==45) {
            fill_intro_slots(audio,39);
            for (unsigned i=0;i<occupants.size();++i) occupants[i]=audio.sound_request_serial(i);
        }
        updated=entry.update(tick);
        if (updated==ISLE_GAME_OK) audio_step();
    }
    const std::string error=entry.message();
    const auto& source=entry.source();
    const bool refused_delayed_cues=source.D_803501E8_82F958.slot==UINT8_MAX &&
        source.D_803501E9_82F959.slot==UINT8_MAX && source.D_803501EA_82F95A.slot==UINT8_MAX;
    // A directly reserved replacement may legitimately lack the GAME playing
    // marker after the previous descriptor retires. Check request ownership.
    bool intact=true;
    for (unsigned i=0;i<occupants.size();++i)
        intact&=occupants[i]!=0 && audio.sound_request_serial(i)==occupants[i];
    const bool running=entry.status()==rainbow::LifecycleStatus::running;
    (void)entry.cancel();
    require(entry.retire_scene() && entry.actors_source().phase==ISLE_RAINBOW_ACTOR_DETACHED &&
            !entry.source().player && !photos.source().owner,
        "Rainbow saturated intro did not join the actual scene");
    native(entry.retire(),"Rainbow saturated intro lifecycle did not retire");
    if (updated!=ISLE_GAME_OK)
        throw std::runtime_error("Rainbow intro failed after a normal occupied-slot rejection: "+error);
    require(refused_delayed_cues && intact && running,
        "Rainbow did not remain active through both genuine slot refusals with unrelated SFX intact");
    require(audio.stop_sound(game_audio::sound_slots)==audio::Error::invalid_parameter,
        "Out-of-range GAME slot validation was lost");
    std::cout<<"Rainbow_natural_intro=running three_delayed_cues=no_slot unrelated_SFX=intact scene_joined=passed\n";
}

template<class Entry,class AudioStep>
void intro_request_reuse(Entry& entry,game_input::Service& input,game_input::HostFrame ports,
        game_audio::Session& audio,AudioStep& audio_step,bool late) {
    constexpr bool rainbow_entry=std::is_same_v<Entry,rainbow::Lifecycle>;
    constexpr bool river_entry=std::is_same_v<Entry,river::Lifecycle>;
    constexpr bool cave_entry=std::is_same_v<Entry,cave::Lifecycle>;
    constexpr bool volcano_entry=std::is_same_v<Entry,volcano::Lifecycle>;
    constexpr bool valley_entry=std::is_same_v<Entry,valley::Lifecycle>;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Intro request fixture omitted actual setup");
    native(entry.initialize_scene(),entry.message());
    const auto& source=entry.source();
    const auto& old=[&]() -> const IsleSoundRequest& {
        if constexpr (rainbow_entry) return source.D_803501E8_82F958;
        else if constexpr (river_entry) return source.actors->D_8033F699_727479;
        else if constexpr (cave_entry) return source.actors->D_8033F698_6C1B48;
        else if constexpr (volcano_entry) return source.actors->volcano_intro_SoundHandle2;
        else if constexpr (valley_entry) return source.actors->D_8034C8B9_825E49;
        else return source.D_80344739_641809;
    }();
    const auto& companion=[&]() -> const IsleSoundRequest& {
        if constexpr (rainbow_entry) return source.D_803501E9_82F959;
        else if constexpr (river_entry) return source.actors->D_8033F698_727478;
        else if constexpr (cave_entry) return source.actors->D_8033F699_6C1B49;
        else if constexpr (volcano_entry) return source.actors->volcano_intro_SoundHandle3;
        else if constexpr (valley_entry) return source.actors->D_8034C8B8_825E48;
        else return source.D_8034473A_64180A;
    }();
    unsigned tick=0;
    while (!old.serial && tick<195) {
        native(entry.update(++tick),entry.message());
        if (!old.serial) audio_step();
    }
    constexpr unsigned original_id=(rainbow_entry || cave_entry)?39:(river_entry || valley_entry)?114:101;
    require(old.serial && companion.serial &&
        audio.playing_sound(old.slot)==original_id && audio.sound_request_serial(old.slot)==old.serial,
        "Real intro did not issue the authored cue requests");
    const bool companion_owned=audio.sound_request_serial(companion.slot)==companion.serial;
    // River and Valley admit their first cue long before the second; it
    // may have ended naturally and already freed the second cue's slot.
    if constexpr (!river_entry && !valley_entry)
        require(companion_owned && old.slot!=companion.slot,"Real intro cues did not own independent slots");
    audio_ok(audio.stop_sound(old.slot),"Could not retire the admitted intro subject");
    const auto replacement_id=late?occupying_sound:original_id;
    int slot=-1;
    audio_ok(audio.play_sound(replacement_id,{0,127,0,1},slot),"Could not issue the independent intro replacement");
    const auto replacement=audio.sound_request_serial(slot);
    require(slot==old.slot && replacement && replacement!=old.serial,
        "Intro replacement did not reuse the exact old slot with a different request");
    if (late) {
        if constexpr (rainbow_entry || cave_entry) {
            const auto& late_cue=[&]() -> const IsleSoundRequest& {
                if constexpr (rainbow_entry) return source.D_803501EA_82F95A;
                else return source.actors->D_8033F69A_6C1B4A;
            }();
            // Cave and Rainbow both issue cue 15 immediately before the
            // authored delayed Stop of their earlier cue 39.
            for (;!late_cue.serial && tick<185;) {
                native(entry.update(++tick),entry.message());
                if (!late_cue.serial) audio_step();
            }
            require(late_cue.serial && audio.playing_sound(late_cue.slot)==15,
                "Intro did not reach the actual delayed Stop window");
        }
    } else {
        ports[0].buttons=0x1000;
        const auto input_read=input.read_and_update();
        require(input_read.error==game_input::Error::none && bool(input_read.read) &&
            input.complete_read(input_read.read,ports).acknowledged==input_read.accepted,
            "Intro Start did not reach actual controller acquisition");
        native(entry.update(++tick),entry.message());
        const auto* player=[&]() -> const IslePlayerSource* {
            if constexpr (rainbow_entry) return source.player;
            else {
                const auto* host=entry.native_host();
                return host && host->root()?&host->root()->source():nullptr;
            }
        }();
        require(player && !player->IsInputDisabled &&
            (!companion_owned || !audio.sound_request_serial(companion.slot)),
            "Intro Start did not resume play and stop its own companion cue");
    }
    const auto survived=audio.sound_request_serial(old.slot)==replacement;
    native(entry.cancel(),"Intro request ownership fixture did not cancel");
    require(entry.retire_scene(),"Intro request ownership fixture did not retire its native scene");
    if constexpr (rainbow_entry) require(!entry.source().player,"Rainbow did not join its Source player");
    else require(entry.scene_join_receipt().joined(),"Intro fixture did not join its NativeHost");
    native(entry.retire(),"Intro request ownership fixture did not retire");
    require(survived,late?"Intro delayed Stop retired an unrelated replacement":
        "Intro Start retired an unrelated same-sample replacement");
    std::cout<<(rainbow_entry?"Rainbow":river_entry?"River":cave_entry?"Cave":volcano_entry?"Volcano":valley_entry?"Valley":"Tunnel")
        <<"_intro_request_reuse=passed late="<<late<<" tick="<<tick<<'\n';
}

template<class Entry,bool slot_pressure=false,class AudioStep>
void intro_skip(const char* course_name,const rom::Snapshot& snapshot,application::Manager& manager,
        game::State& state,game_input::Service& input,game_audio::Session& audio,
        host::GtlClock& clock,application::Photos& photos,world::ModuleState& module,
        game_input::HostFrame ports,AudioStep& audio_step) {
    auto made=Entry::create(snapshot,manager,state,input,audio,clock,photos,module,0,true,
        course::EntryNativeProfile::hosted_canonical_image);
    require(bool(made),made.message.data());
    auto& entry=*made.lifecycle;
    native(entry.resume(),entry.message());
    native(entry.initialize_scene(),entry.message());
    auto& host=*entry.native_host();
    auto& cart=*host.cart();
    auto* object=cart.source()->cartGObj;
    const auto handle=cart.instance(object);
    require(bool(handle),"Course intro did not install the real cart");
    std::uint32_t tick=0;
    constexpr bool river_audio = std::is_same_v<Entry,river::Lifecycle>;
    constexpr bool cave_scene=std::is_same_v<Entry,cave::Lifecycle>;
    constexpr bool authored_effect=!slot_pressure && (cave_scene || std::is_same_v<Entry,volcano::Lifecycle>);
    constexpr unsigned intro_budget=slot_pressure?(cave_scene?175u:85u):river_audio?3u:authored_effect?8u:290u;
    struct EffectFixture {
        player::cart::Owner& owner;
        menu::RetainedEffectAttachment attachment{};
    } fixture{cart};
    if constexpr (authored_effect) {
        // Cave and Volcano do not emit a node FX event in the early skip
        // window of this fixture. Issue a real attachment through their
        // Cart's own fenced callback, rather than fabricate a loan or delete.
        if constexpr (std::is_same_v<Entry,volcano::Lifecycle>) {
            auto& effects=host.actors()->effects();
            const auto spawned=effects.create_particle(3,0,{17,29,41},{2,3,4});
            require(bool(spawned.status) && spawned.spawned,"Volcano could not admit the authored test particle");
            const auto particle=[&] {
                menu::EffectParticleView view{};
                for (std::size_t i=0;effects.particle(i,view);++i)
                    if (view.effect_id==spawned.effect_id) return view;
                throw std::runtime_error("Volcano lost a live intro particle");
            };
            const auto before=particle();
            native(entry.update(++tick),entry.message());
            audio_step();
            const auto after=particle();
            require(after.lifetime+1==before.lifetime && after.size>before.size,
                "Volcano froze the actual FX particle during its intro");
        } else {
            native(entry.update(++tick),entry.message());
            audio_step();
        }
        require(bool(cart.set_callback(object,+[](void* user,const IslePlayerCartNode* node,int32_t,float) {
            auto& effect=*static_cast<EffectFixture*>(user);
            if (!effect.attachment) effect.attachment=effect.owner.retain_effect_node(node);
        },&fixture)) &&
            bool(cart.set_animation(cart.outro_model(),cart.outro_material(),150.0f,1.0f)),
            "Could not stage the actual Cart callback to author the skip-window effect loan");
    }
    while (tick<intro_budget && (slot_pressure || !cart.membership(handle).effect_node_holds)) {
        if constexpr (slot_pressure) {
            if (tick==35) audio_ok(audio.stop_sounds(),"Course could not prepare the ten occupied slots");
            if (tick==45) fill_intro_slots(audio,cave_scene?39:21);
        }
        const auto updated=entry.update(++tick);
        if constexpr (slot_pressure) {
            if (updated!=ISLE_GAME_OK)
                throw std::runtime_error(std::string(course_name)+" intro failed after a normal occupied-slot rejection: "+entry.message());
        }
        native(updated,entry.message());
        audio_step();
    }
    if constexpr (slot_pressure) {
        require(intro_slots_intact(audio),"Intro cleanup displaced an unrelated occupied sound");
        require(audio.stop_sound(game_audio::sound_slots)==audio::Error::invalid_parameter,
                "Out-of-range GAME slot validation was lost");
    }
    const auto before=cart.membership(handle);
    const auto& player=host.root()->source();
    require(before.live && !player.D_80382D04_523114 && (slot_pressure || river_audio || before.effect_node_holds>0),
        "Course did not reach the requested live intro state before Start");
    if constexpr (authored_effect) {
        menu::EffectWorld world{};
        require(fixture.attachment.resolve(world),"Authored Cart FX loan did not resolve before Start");
    }
    constexpr std::uint16_t start_button=0x1000;
    const auto publish=[&](std::uint16_t buttons) {
        ports[0].buttons=buttons;
        const auto request=input.read_and_update();
        require(request.error==game_input::Error::none && bool(request.read) &&
            input.complete_read(request.read,ports).acknowledged==request.accepted,
            "Intro software controller did not publish its requested sample");
    };
    publish(start_button);
    const auto updated=entry.update(++tick);
    const std::string first_error=entry.message();
    const bool resumed=updated==ISLE_GAME_OK && entry.status()==course::LifecycleStatus::running &&
        !host.root()->source().IsInputDisabled && !host.root()->source().IsPaused;
    const auto after=cart.membership(handle);
    const bool retired_logically=after.retiring && !after.joined && (slot_pressure || river_audio || after.effect_node_holds>0);
    fixture.attachment={};
    unsigned escaped_intro_cues=0;
    bool travelled_after_controls=false;
    if (resumed) {
        if constexpr (slot_pressure)
            require(intro_slots_intact(audio),"Start stopped an unrelated occupied sound");
        publish(0);
        // The River cues are scheduled at intro frames 60 and 178.
        // A missing presentation must not keep their source process alive.
        constexpr unsigned gameplay_ticks=river_audio?190u:8u;
        const auto accepted_before=audio.accepted_frames();
        for (unsigned i=0;i<gameplay_ticks;++i) {
            const auto position=player.movement.position;
            native(entry.update(++tick),entry.message());
            audio_step();
            const auto next=player.movement.position;
            travelled_after_controls|=player.D_80382D04_523114 &&
                !player.IsInputDisabled && !player.IsPaused &&
                (position.x!=next.x || position.y!=next.y || position.z!=next.z);
            if constexpr (river_audio) {
                for (unsigned slot=0;slot<game_audio::sound_slots;++slot) {
                    const auto sound=audio.playing_sound(slot);
                    if (sound==21) escaped_intro_cues|=1u;
                    if (sound==114) escaped_intro_cues|=2u;
                }
            }
        }
        if constexpr (river_audio)
            require(audio.accepted_frames()>accepted_before,"River Audio did not service the full delayed cue window");
    }

    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (entry.cancel()!=ISLE_GAME_OK && std::chrono::steady_clock::now()<deadline) {
        (void)entry.poll();
        std::this_thread::yield();
    }
    require(entry.retire_scene() && entry.scene_join_receipt().joined() && !entry.result() && !photos.source().owner,
        "Course scene and its real cart effect borrowers did not drain");
    native(entry.retire(),"Intro-skip entry did not retire");
    if (!resumed) throw std::runtime_error(std::string(course_name)+" Start did not restore normal gameplay: "+first_error);
    if (escaped_intro_cues)
        throw std::runtime_error("River skipped intro emitted delayed cue mask="+std::to_string(escaped_intro_cues));
    require(retired_logically,"Early Start bypassed logical Cart retirement");
    require(travelled_after_controls,"Early Start did not restore the actual Player control gate and course movement");
    std::cout<<course_name<<"_early_Start=passed controls_and_movement_restored=passed scene_joined=passed";
    if constexpr (river_audio) std::cout<<" delayed_intro_audio=cancelled\n";
    else if constexpr (slot_pressure) std::cout<<" intro_sound_slots=full_controller_survived\n";
    else std::cout<<" actual_cart_FX=retained fixture="<<(authored_effect?"authored":"natural")<<'\n';
}

template<class Entry,class FailAudio>
void audio_cancellation(Entry& entry,application::Photos& photos,game_audio::Session& audio,
        bool terminal_audio,const FailAudio& fail_audio) {
    using Status=decltype(entry.status());
    constexpr bool is_tunnel=std::is_same_v<Entry,tunnel::Lifecycle>;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Cancellation fixture omitted actual course setup");
    native(entry.initialize_scene(),entry.message());
    require(entry.status()==Status::running && entry.error()==ISLE_GAME_OK &&
        entry.source().player && photos.source().owner,"Cancellation fixture omitted live scene borrowers");

    int sound_slot=-1;
    if (terminal_audio) fail_audio();
    else {
        // Leave a viable SFX request for cancellation to stop before the next audio tick.
        audio_ok(audio.play_sound(14,{},sound_slot),"Healthy cancellation SFX request failed");
        require(sound_slot>=0 && audio.sound_request_serial(static_cast<unsigned>(sound_slot)),
            "Healthy cancellation fixture omitted the pending SFX request");
    }

    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (true) {
        const auto cancelled=entry.cancel();
        if (cancelled==ISLE_GAME_OK) break;
        if (cancelled!=ISLE_GAME_INVALID_STATE || std::chrono::steady_clock::now()>=deadline) {
            // Record the failed join before a live owner's destructor terminates.
            std::cerr<<(is_tunnel?"Tunnel":"Rainbow")<<" audio cancellation did not join: cancel="<<cancelled
                <<" scene_error="<<entry.error()<<" audio_error="<<static_cast<unsigned>(audio.error())
                <<" first_error="<<entry.message()<<std::endl;
            throw std::runtime_error("Course audio cancellation did not join");
        }
        (void)entry.poll();
        std::this_thread::yield();
    }
    const auto error=terminal_audio?ISLE_GAME_EXECUTION_FAILURE:ISLE_GAME_OK;
    const std::string diagnostic=entry.message();
    require(entry.error()==error && entry.status()==(terminal_audio?Status::failed:Status::cancelled) &&
        (!terminal_audio || !diagnostic.empty()),"Course cancellation lost or manufactured a scene failure");
    require(entry.retire_scene() && !entry.source().player && !photos.source().owner &&
        !entry.graphics_busy() && !entry.completed_frame() &&
        !entry.source().scene_completion_ready && !entry.result(),
        "Course cancellation retained scene borrowers or acknowledged normal completion");
    if constexpr (is_tunnel) {
        const auto* host=entry.native_host();
        require(entry.entry_joined() && entry.scene_join_receipt().joined() && host && host->retired() &&
            !host->game() && !host->root() && !host->renderer() && host->error()==error,
            "Tunnel cancellation did not finish the real NativeHost join");
    } else {
        require(entry.actors_source().phase==ISLE_RAINBOW_ACTOR_DETACHED &&
            !entry.actors_source().nativeGame,"Rainbow cancellation did not detach the real actor owner");
    }
    if (sound_slot>=0)
        require(!audio.sound_request_serial(static_cast<unsigned>(sound_slot)),
            "Ordinary cancellation did not stop the healthy pending SFX request");
    native(entry.retire(),"Cancelled course could not retire its entry owner");
    require(entry.status()==Status::retired && entry.error()==error &&
        diagnostic==entry.message() && !entry.result(),"Course owner retirement replaced its first result");
    std::cout<<(is_tunnel?"Tunnel":"Rainbow")<<"_course_audio_cancellation=passed terminal_Session="<<terminal_audio
        <<" native_borrowers_joined=passed\n";
}

template<class Entry,class AudioStep>
void movement_request_reuse(Entry& entry,game_audio::Session& audio,
        const private_audio::Capture& capture,AudioStep& audio_step,bool volume) {
    constexpr bool cave_entry=std::is_same_v<Entry,cave::Lifecycle>;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Movement request fixture omitted actual SceneSetup");
    native(entry.initialize_scene(),entry.message());
    auto& adapter=entry.adapter();
    const auto move=[&](int block,float fraction) {
        if constexpr (cave_entry)
            native(isle_cave_actor_invoke_movement(&adapter.actors,block,fraction),"Actual Cave movement failed");
        else
            native(isle_valley_lifecycle_invoke_movement(&adapter.source,block,fraction),"Actual Valley movement failed");
    };
    move(0,0);
    move(0,.01f);
    const auto old=[&] {
        if constexpr (cave_entry) return adapter.actors.D_8033E148_6C05F8;
        else return adapter.actors.D_8034C8C8_825E58[volume?0:1];
    }();
    require(old.serial && audio.sound_request_serial(old.slot)==old.serial &&
        audio.playing_sound(old.slot)==(!cave_entry && volume?0x22:0x21),
        "Movement did not issue its actual subject cue");
    if constexpr (!cave_entry) {
        if (volume) {
            const auto companion=adapter.actors.D_8034C8C8_825E58[1];
            require(companion.serial && companion.slot!=old.slot &&
                audio.sound_request_serial(companion.slot)==companion.serial,
                "Valley movement did not start its independent finish-at-.26 cue");
            move(0,.26f);
            require(!audio.sound_request_serial(companion.slot),
                "Valley movement did not stop its still-owned cue at .26");
        }
    }
    audio_ok(audio.stop_song(0),"Could not isolate movement SFX from BGM");
    audio_ok(audio.stop_sound(old.slot),"Could not retire the movement subject");
    int slot=-1;
    audio_ok(audio.play_sound(occupying_sound,{static_cast<std::uint16_t>(volume?0:0x4000),127,0,1},slot),
        "Could not issue an independent movement replacement");
    const auto replacement=audio.sound_request_serial(slot);
    require(slot==old.slot && replacement && replacement!=old.serial,
        "Movement replacement did not occupy the exact old slot");
    bool preserved=false;
    if (volume) {
        require(capture_peak(capture,audio_step)==0,"Movement replacement was not initially silent");
        if constexpr (cave_entry) move(0,.025f);
        else move(1,.95f);
        preserved=capture_peak(capture,audio_step)==0;
        audio_ok(audio.sound_volume(slot,0x6000),"Could not raise the movement replacement's own volume");
        require(capture_peak(capture,audio_step)>0,"Movement replacement was not audible under its own volume");
    } else {
        if constexpr (cave_entry) {
            move(0,.025f);
            move(1,0);
        } else {
            move(0,.26f);
        }
        preserved=audio.sound_request_serial(slot)==replacement;
    }
    native(entry.cancel(),"Movement ownership fixture did not cancel");
    require(entry.retire_scene() && entry.scene_join_receipt().joined(),
        "Movement ownership fixture did not join its NativeHost");
    native(entry.retire(),"Movement ownership fixture did not retire");
    require(preserved,volume?"Movement changed unrelated replacement PCM":"Movement stopped an unrelated replacement");
    std::cout<<(cave_entry?"Cave":"Valley")<<"_movement_request_reuse=passed volume="<<volume<<'\n';
}

struct ReusedSlot { int slot; std::uint64_t serial; };
struct NoAudioStep { void operator()() const noexcept {} };
template<class Reclaim=NoAudioStep>
ReusedSlot recycle_sound(game_audio::Session& audio,IsleSoundRequest old,unsigned old_id,
        unsigned replacement_id,std::uint16_t volume,Reclaim reclaim={}) {
    require(old.serial && audio.sound_request_serial(old.slot)==old.serial &&
        audio.playing_sound(old.slot)==static_cast<int>(old_id),"Actual cue did not own its sound request");
    audio_ok(audio.stop_sound(old.slot),"Could not retire the subject sound");
    reclaim(); // A bound previous voice may still own the slot's physical lease.
    // Short earlier cues can free lower slots during a running scene. Hold
    // those slots only during this synchronous exact-slot replacement.
    std::array<int,game_audio::sound_slots> temporary{};
    unsigned occupied=0;
    int slot=-1;
    for (;;) {
        audio_ok(audio.play_sound(replacement_id,{volume,127,0,1},slot),"Could not issue the replacement sound");
        if (slot==old.slot) break;
        require(slot>=0 && slot<old.slot && occupied<static_cast<unsigned>(old.slot),
            "Did not recycle the exact old sound slot");
        temporary[occupied++]=slot;
    }
    const auto serial=audio.sound_request_serial(slot);
    for (unsigned i=0;i<occupied;++i)
        audio_ok(audio.stop_sound(temporary[i]),"Could not release a temporary lower SFX slot");
    require(serial && serial!=old.serial,"Replacement did not own a distinct request");
    return {slot,serial};
}

template<class AudioStep>
void dash_request_reuse(river::Lifecycle& entry,game_input::Service& input,game_input::HostFrame ports,
        game_audio::Session& audio,AudioStep& audio_step,bool forced) {
    native(entry.resume(),entry.message());
    native(entry.initialize_scene(),entry.message());
    auto& player=entry.native_host()->root()->source();
    constexpr std::uint16_t start=0x1000,dash=0x10;
    const auto publish=[&](std::uint16_t buttons) {
        ports[0].buttons=buttons;
        const auto request=input.read_and_update();
        require(request.error==game_input::Error::none && bool(request.read) &&
            input.complete_read(request.read,ports).acknowledged==request.accepted,
            "Dash controller input not acknowledged");
    };
    unsigned tick=0;
    const auto step=[&] { native(entry.update(++tick),entry.message()); audio_step(); };
    const auto newest=[&](int id) {
        IsleSoundRequest result{};
        for (unsigned slot=0;slot<game_audio::sound_slots;++slot) {
            const auto serial=audio.sound_request_serial(slot);
            if (serial>result.serial && audio.playing_sound(slot)==id)
                result={static_cast<std::uint8_t>(slot),serial};
        }
        return result;
    };
    while (tick<8) step();
    publish(start); step(); publish(0);
    while (player.IsInputDisabled && tick<300) step();
    require(!player.IsInputDisabled && player.IsDashEngineAvailable,"River did not admit ordinary Dash input");
    const auto wait_for_cue=[&](int id,std::uint64_t previous) {
        auto current=newest(id);
        for (unsigned n=0;n<45 && current.serial<=previous;++n) { step(); current=newest(id); }
        if (current.serial<=previous)
            std::cerr<<"Dash fixture input="<<player.input.current_buttons<<" disabled="<<int(player.IsInputDisabled)
                <<" forced="<<int(player.ForceDashEngineDisabled)<<" timeout="<<player.DashEngineSoundTimeout
                <<" speed="<<player.DashEngineSpeedMult<<'\n';
        return current;
    };
    const auto prior_stop=newest(15).serial;
    publish(dash);
    const auto normal=wait_for_cue(14,0);
    require(normal.serial && player.DashEngineSpeedMult==3,"R did not start the genuine Dash engine");
    publish(0);
    const auto normal_stop=wait_for_cue(15,prior_stop).serial;
    require(audio.sound_request_serial(normal.slot)!=normal.serial && normal_stop>prior_stop &&
        player.DashEngineSpeedMult==1,"Ordinary R release did not stop the owned engine and emit its release cue");
    for (unsigned n=0;n<12;++n) step();
    publish(dash);
    const auto old=wait_for_cue(14,normal.serial);
    require(old.serial>normal.serial,"Dash did not start again after its ordinary release cooldown");
    const auto replacement=recycle_sound(audio,old,14,14,0x4000,[&] { settle_audio(audio_step); });
    if (forced) player.ForceDashEngineDisabled=1;
    else publish(0);
    const auto stopped=wait_for_cue(15,normal_stop);
    const bool preserved=audio.sound_request_serial(replacement.slot)==replacement.serial;
    const bool released=stopped.serial>normal_stop && player.DashEngineSpeedMult==1;
    native(entry.cancel(),"Dash ownership fixture did not cancel");
    require(entry.retire_scene() && entry.scene_join_receipt().joined(),"Dash ownership fixture did not join its NativeHost");
    native(entry.retire(),"Dash ownership fixture did not retire");
    require(released,"Dash end lost the real release cue or retained the speed boost");
    require(preserved,"Dash release stopped the same-ID replacement in its former sound slot");
    std::cout<<"River_Dash_request_reuse=passed forced="<<forced<<'\n';
}

template<class Entry,class AudioStep>
void regional_movement_request_reuse(Entry& entry,game_audio::Session& audio,
        const private_audio::Capture& capture,AudioStep& audio_step,bool volume) {
    constexpr bool tunnel_entry=std::is_same_v<Entry,tunnel::Lifecycle>;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Regional movement omitted actual course setup");
    native(entry.initialize_scene(),entry.message());
    auto& adapter=entry.adapter();
    auto& actors=adapter.actors;
    const auto move=[&](int block,float fraction) {
        if constexpr (tunnel_entry)
            native(isle_tunnel_lifecycle_movement(&adapter.source,block,fraction),"Actual Tunnel movement failed");
        else
            native(isle_volcano_actor_invoke_sounds(&actors,block,fraction),"Actual Volcano movement failed");
    };
    if constexpr (tunnel_entry) {
        // Isolate the sound branch selected by the Zapdos event. Actual
        // source transitions below, not a stock playthrough of that puzzle.
        actors.D_803430F8_6401C8=1;
        move(0,0); move(0,.1f); move(0,.91f); move(0,.94f); move(1,.14f); move(2,.11f); move(2,.95f);
    } else {
        move(0,0); move(0,.005f); move(0,.02f);
    }

    bool preserved=false;
    if (volume) {
        const auto replacement=[&] {
            if constexpr (tunnel_entry) return recycle_sound(audio,actors.D_803430FC_6401CC,48,occupying_sound,0);
            else return recycle_sound(audio,actors.volcano_SoundHandle3,54,occupying_sound,0);
        }();
        for (unsigned slot=0;slot<game_audio::sound_slots;++slot)
            if (static_cast<int>(slot)!=replacement.slot && audio.sound_request_serial(slot))
                audio_ok(audio.stop_sound(slot),"Could not isolate the replacement SFX");
        audio_ok(audio.stop_song(0),"Could not silence main music for the movement gain check");
        audio_ok(audio.stop_song(1),"Could not silence auxiliary music for the movement gain check");
        require(capture_peak(capture,audio_step)==0,"Regional movement replacement was not initially silent");
        if constexpr (tunnel_entry) move(3,.08f);
        else move(0,.51f);
        preserved=capture_peak(capture,audio_step)==0;
        audio_ok(audio.sound_volume(replacement.slot,0x6000),"Could not raise the replacement's own gain");
        require(capture_peak(capture,audio_step)>0,"Replacement was not audible under its own volume control");
    } else if constexpr (tunnel_entry) {
        const auto short_loop=recycle_sound(audio,actors.D_803430FC_6401CC,48,48,0);
        const auto long_loop=recycle_sound(audio,actors.D_803430FD_6401CD,47,47,0);
        move(3,.11f); move(4,.31f); move(5,.31f);
        preserved=audio.sound_request_serial(short_loop.slot)==short_loop.serial &&
            audio.sound_request_serial(long_loop.slot)==long_loop.serial;
    } else {
        const auto first=actors.volcano_SoundHandle3;
        require(first.serial && audio.sound_request_serial(first.slot)==first.serial,
            "First Volcano 54 episode did not own its request");
        move(0,.51f); move(1,.87f);
        require(!audio.sound_request_serial(first.slot),"Volcano did not stop its owned first 54 episode");
        move(3,.01f); move(3,.11f); move(3,.26f); move(3,.36f);
        const auto second=actors.volcano_SoundHandle3;
        require(second.serial!=first.serial,"Volcano's second 54 episode reused the first serial");
        const auto loop54=recycle_sound(audio,second,54,occupying_sound,0);
        const auto loop57=recycle_sound(audio,actors.volcano_SoundHandle4,57,occupying_sound,0);
        move(3,.89f); move(3,.91f); move(5,.17f);
        preserved=audio.sound_request_serial(loop54.slot)==loop54.serial &&
            audio.sound_request_serial(loop57.slot)==loop57.serial;
    }
    native(entry.cancel(),"Regional movement did not cancel");
    require(entry.retire_scene() && entry.scene_join_receipt().joined(),"Regional movement did not join its NativeHost");
    native(entry.retire(),"Regional movement did not retire");
    require(preserved,volume?"Regional movement changed unrelated replacement PCM":
        "Regional movement stopped an unrelated replacement");
    std::cout<<(tunnel_entry?"Tunnel":"Volcano")<<"_movement_request_reuse=passed volume="<<volume<<'\n';
}

template<class Entry,class AudioStep>
void cutscene_request_reuse(Entry& entry,game_input::Service& input,
        game_input::HostFrame ports,game_audio::Session& audio,const private_audio::Capture& capture,
        AudioStep& audio_step) {
    constexpr bool river_entry=std::is_same_v<Entry,river::Lifecycle>;
    constexpr bool valley_entry=std::is_same_v<Entry,valley::Lifecycle>;
    constexpr auto course_name=river_entry?"River":valley_entry?"Valley":"Tunnel";
    constexpr unsigned early_id=river_entry||valley_entry?36:56;
    constexpr unsigned late_id=river_entry||valley_entry?33:14;
    constexpr unsigned stop_frame=river_entry||valley_entry?200:580;
    constexpr unsigned inspect_frame=river_entry||valley_entry?840:700;
    native(entry.resume(),entry.message());
    native(entry.initialize_scene(),entry.message());
    ports[0].buttons=0x1000;
    for (unsigned tick=1;tick<=8;++tick) {
        if (tick==8) {
            const auto request=input.read_and_update();
            require(request.error==game_input::Error::none && bool(request.read) &&
                input.complete_read(request.read,ports).acknowledged==request.accepted,
                "Cutscene fixture could not skip the normal intro");
        }
        native(entry.update(tick),entry.message());
    }
    auto& actors=entry.adapter().actors;
    // Use a real registered OM owner for the authored helper's creation.
    // This isolates the sound coroutine from the alternate entrance trigger.
    auto& host=*entry.native_host();
    IsleGameProcess* launch=nullptr;
    native(isle_game_add_source_process(host.game(),host.reference_owner(),+[](IsleGameObject* object) {
        if constexpr (river_entry) func_802E1CBC_6C9A9C(isle_river_actor_current(object));
        else if constexpr (valley_entry) func_802D0700_7A9C90(isle_valley_actor_current(object));
        else func_802EDAE8_5EABB8(isle_tunnel_actor_require(object));
    },ISLE_GAME_STACKFUL,1,&launch),"Alternate sound process was not scheduled");
    const auto counter=[&] {
        if constexpr (river_entry) return static_cast<unsigned>(actors.D_8033F67C_72745C);
        else if constexpr (valley_entry) return static_cast<unsigned>(actors.D_8034E0AC_82763C);
        else return static_cast<unsigned>(actors.D_8034474C_64181C);
    };
    const auto& early_request=[&]() -> const IsleSoundRequest& {
        if constexpr (river_entry) return actors.D_8033F680_727460;
        else if constexpr (valley_entry) return actors.D_8034E0B0_827640;
        else return actors.D_80344750_641820;
    }();
    const auto& late_request=[&]() -> const IsleSoundRequest& {
        if constexpr (river_entry) return actors.D_8033F681_727461;
        else if constexpr (valley_entry) return actors.D_8034E0B1_827641;
        else return actors.D_80344751_641821;
    }();
    ReusedSlot early{-1,0},late{-1,0};
    unsigned tick=8;
    bool early_preserved=false;
    while (tick<inspect_frame+50 && counter()<inspect_frame) {
        native(entry.update(++tick),entry.message());
        if (!early.serial && early_request.serial)
            early=recycle_sound(audio,early_request,early_id,occupying_sound,0);
        if (!late.serial && late_request.serial)
            late=recycle_sound(audio,late_request,late_id,occupying_sound,0,[&] { settle_audio(audio_step); });
        if (counter()==stop_frame+1)
            early_preserved=early.serial && audio.sound_request_serial(early.slot)==early.serial;
        // Keep the Audio queue moving without capturing the whole cutscene.
        if (tick%8==0) audio_step();
    }
    for (unsigned slot=0;slot<game_audio::sound_slots;++slot)
        if (static_cast<int>(slot)!=late.slot && audio.sound_request_serial(slot))
            audio_ok(audio.stop_sound(slot),"Could not isolate the cutscene's replacement SFX");
    audio_ok(audio.stop_song(0),"Could not silence cutscene main music");
    audio_ok(audio.stop_song(1),"Could not silence cutscene auxiliary music");
    // The preceding authored blasts leave reverb after their voices retire.
    // Drain that tail without advancing the independent sound coroutine.
    for (unsigned i=0;i<5;++i) settle_audio(audio_step);
    const bool reached=counter()==inspect_frame && late.serial &&
        audio.sound_request_serial(late.slot)==late.serial;
    const auto muted_peak=capture_peak(capture,audio_step);
    audio_ok(audio.sound_volume(late.slot,0x6000),"Could not raise the cutscene replacement's own volume");
    const auto [left,right]=capture_peaks(capture,audio_step);
    const auto audible_peak=std::max(left,right);
    native(entry.cancel(),"Alternate cutscene fixture did not cancel");
    require(entry.retire_scene() && entry.scene_join_receipt().joined(),"Alternate cutscene did not join its NativeHost");
    native(entry.retire(),"Alternate cutscene fixture did not retire");
    require(reached,"Alternate cutscene did not reach its authored ramp windows");
    if (!early_preserved) throw std::runtime_error(std::string(course_name)+" alternate cutscene stopped an unrelated replacement");
    // The mixed endpoint can still contain a small tail. The independent
    // voice must remain much quieter until its own gain is raised and retain
    // its one-sided pan. Leave headroom for the tail without masking Valley's
    // quietest authored gain ramp.
    if (7*muted_peak>=audible_peak) throw std::runtime_error(std::string(course_name)+" alternate cutscene changed unrelated replacement gain");
    if (3*std::min(left,right)>=audible_peak) throw std::runtime_error(std::string(course_name)+" alternate cutscene changed unrelated replacement pan");
    std::cout<<course_name<<"_cutscene_request_reuse=passed delayed_stop_and_ramps"
        <<" muted_peak="<<muted_peak<<" left_peak="<<left<<" right_peak="<<right<<'\n';
}

template<class Entry,class AudioStep>
std::size_t rail_ending_request_reuse(Entry& entry,game_input::Service& input,
        game_input::HostFrame ports,game_audio::Session& audio,private_audio::Capture& capture,
        AudioStep& audio_step) {
    constexpr bool tunnel_entry=std::is_same_v<Entry,tunnel::Lifecycle>;
    constexpr bool volcano_entry=std::is_same_v<Entry,volcano::Lifecycle>;
    constexpr bool river_entry=std::is_same_v<Entry,river::Lifecycle>;
    constexpr bool valley_entry=std::is_same_v<Entry,valley::Lifecycle>;
    constexpr bool rainbow_entry=std::is_same_v<Entry,rainbow::Lifecycle>;
    constexpr auto course_name=tunnel_entry?"Tunnel":volcano_entry?"Volcano":river_entry?"River":
        valley_entry?"Valley":rainbow_entry?"Rainbow":"Cave";
    constexpr unsigned wait_frames=river_entry?200:valley_entry?230:rainbow_entry?280:220;
    native(entry.resume(),entry.message());
    native(entry.initialize_scene(),entry.message());
    const auto publish=[&](std::uint16_t buttons) {
        ports[0].buttons=buttons;
        const auto request=input.read_and_update();
        require(request.error==game_input::Error::none && bool(request.read) &&
            input.complete_read(request.read,ports).acknowledged==request.accepted,
            "Course ending controller input was not acknowledged");
    };
    constexpr std::uint16_t start=0x1000,dash=0x10;
    const auto& actors=entry.actors_source();
    const auto& original=[&]() -> const IsleSoundRequest& {
        if constexpr (tunnel_entry) return actors.D_802F0160_5ED230;
        else if constexpr (volcano_entry) return actors.volcano_gate_SoundHandle;
        else if constexpr (river_entry) return actors.D_802E4470_6CC250;
        else if constexpr (valley_entry) return actors.D_802EC710_7C5CA0;
        else if constexpr (rainbow_entry) return actors.D_8034AF30_82A6A0;
        else return actors.D_802C7FC0_64A470;
    }();
    using Status=decltype(entry.status());
    constexpr unsigned trailing_cue=0x29;
    unsigned tick=0,original_tick=0,stop_tick=0;
    ReusedSlot replacement{-1,0};
    std::size_t captured_before_reuse=0;
    bool preserved=false;
    // The Rainbow course stays in place; Mew's auxiliary admits the gate
    // only after its authored pair of 7200 and 1800 waits.
    constexpr unsigned rail_frames=rainbow_entry?12000:5500;
    for (;tick<rail_frames && entry.status()==Status::running && !stop_tick;) {
        // Skip the opening normally, then keep Dash held for the real course.
        if (tick==8) publish(start);
        if (tick==9) publish(dash);
        if constexpr (volcano_entry) {
            const auto* player=entry.native_host()->root()?&entry.native_host()->root()->source():nullptr;
            // On the small straight obstruction, throw only when the real
            // cart is stopped, controls are live, and B is ready again.
            if (player && tick>9 && player->IsCartStopped && !player->IsInputDisabled && !original_tick)
                publish(static_cast<std::uint16_t>(dash|(player->ThrowItemTimeout==0 &&
                    !(player->input.current_buttons&0x4000)?0x4000:0)));
        }
        native(entry.update(++tick),entry.message());
        if (!original_tick && original.serial) {
            original_tick=tick;
            replacement=recycle_sound(audio,original,0x27,occupying_sound,0);
        }
        if (original_tick && tick>=original_tick+wait_frames) {
            for (unsigned i=0;i<game_audio::sound_slots;++i)
                if (audio.playing_sound(i)==static_cast<int>(trailing_cue) && audio.sound_request_serial(i)) {
                    stop_tick=tick;
                    preserved=audio.sound_request_serial(replacement.slot)==replacement.serial;
                    break;
                }
        }
        if (capture.used>capture.samples.size()/2) {
            // No sample-level assertions here. Reuse storage, but keep the
            // total submitted sample count for the common drain assertion.
            captured_before_reuse+=capture.used;
            capture.used=0;
        }
        audio_step();
    }
    native(entry.cancel(),"Course ending ownership fixture did not cancel");
    require(entry.retire_scene(),"Course ending ownership fixture did not retire its scene");
    if constexpr (rainbow_entry)
        require(!entry.source().player && entry.actors_source().phase==ISLE_RAINBOW_ACTOR_DETACHED,
            "Rainbow ending did not join its real player and actor source");
    else
        require(entry.scene_join_receipt().joined(),"Course ending ownership fixture did not join its NativeHost");
    native(entry.retire(),"Course ending ownership fixture did not retire");
    require(original_tick && stop_tick>=original_tick+wait_frames,
        "Course did not reach the authored delayed ending Stop on the normal rail");
    if (!preserved) throw std::runtime_error(std::string(course_name)+" ending stopped an unrelated replacement");
    std::cout<<course_name<<"_ending_request_reuse=passed cue_tick="<<original_tick
        <<" stop_tick="<<stop_tick<<'\n';
    return captured_before_reuse;
}

void install_authored_cave_music(game_audio::Resources& resources) {
    // Alias the S1 slots to a single authored CC91 + note, not the Original
    // score. Check the actual cue selection separately on the Player below.
    constexpr unsigned offset=4+8*(cave_cue+1), track=68;
    constexpr std::array<unsigned,12> note{
        0, 0xb0, 91, 1, 0, 0x90, 60, 100, 48, 48, 0xff, 0x2f};
    auto bytes=std::make_shared<audio::Bytes>(offset+track+note.size());
    audio_test::put16(*bytes,0,0x5331);
    audio_test::put16(*bytes,2,cave_cue+1);
    for (unsigned slot=0;slot<=cave_cue;++slot) {
        audio_test::put32(*bytes,4+slot*8,offset);
        audio_test::put32(*bytes,8+slot*8,track+note.size());
    }
    audio_test::put32(*bytes,offset,track);
    audio_test::put32(*bytes,offset+64,48);
    for (std::size_t i=0;i<note.size();++i) (*bytes)[offset+track+i]=std::byte(note[i]);
    auto songs=audio::hydrate_sequences(bytes);
    auto bank=audio_test::Fixture{}.decode();
    require(bool(songs) && bool(bank),"Authored Cave music fixture did not decode");
    resources.sequences=std::move(songs.asset);
    resources.music=std::move(bank.asset);
    resources.coefficients=audio_test::coefficients();
}

template<class AudioStep>
void cave_player_reverb(const rom::Snapshot& snapshot,application::Manager& manager,
        game::State& state,game_input::Service& input,game_audio::Session& audio,
        host::GtlClock& clock,application::Photos& photos,world::ModuleState& module,AudioStep& audio_step) {
    auto made=cave::Lifecycle::create(snapshot,manager,state,input,audio,clock,photos,module,0,true,
        course::EntryNativeProfile::hosted_canonical_image);
    require(bool(made),made.message.data());
    auto& entry=*made.lifecycle;
    native(entry.resume(),entry.message());
    require(entry.pending_setup(),"Typed Cave entry did not request its actual SceneSetup");
    native(entry.initialize_scene(),entry.message());
    auto& actors=entry.adapter().actors;
    native(isle_cave_actor_invoke_movement(&actors,0,0.f),"Cave entrance movement failed");
    native(isle_cave_actor_invoke_movement(&actors,0,0.01f),"Cave cue-selection movement failed");
    const auto selected=entry.native_host()->root()->source().LevelBGMSongID;
    require(selected==cave_cue,"Cave movement did not select its entrance cue");
    // Bind only the selected authored note. Cancel entrance SFX before the
    // first retrace, and drive binding explicitly rather than time the cart.
    audio_ok(audio.stop_sounds(),"Cave entrance SFX isolation failed");
    audio_ok(audio.play_song(0,static_cast<unsigned>(selected)),"Selected Cave cue request failed");

    constexpr int expected_mix=1+20; // Authored CC91 plus Original player offset.
    const auto pan=audio_test::coefficients().pan;
    int mix=-1;
    for (unsigned n=0;n<24 && mix<0;++n) {
        const auto task=audio_step();
        const auto words=audio.service().rdram_words();
        for (auto at=task.command_address;at<task.command_address+task.command_bytes;at+=8) {
            if ((words[at/4]&0xffff0000u)!=0x09080000u) continue;
            for (unsigned m=0;m<pan.size();++m) {
                if ((words[at/4]&0xffffu)==pan[m] && words[at/4+1]==pan[127u-m]) {
                    mix=static_cast<int>(m);
                    break;
                }
            }
        }
    }
    native(entry.retire(),"Typed Cave retirement failed");
    if (mix!=expected_mix)
        throw std::runtime_error("Cave bound cue AUX mix: expected 21, observed "+std::to_string(mix));
    std::cout<<"Cave_actual_movement_cue=13 authored_CC91=1 RSP_AUX_mix="<<mix<<'\n';
}

void run(const std::filesystem::path& rom_path,const std::filesystem::path& profile,Mode mode,bool terminal_audio) {
    require(std::filesystem::is_directory(profile) && !std::filesystem::is_symlink(profile) &&
        std::filesystem::is_empty(profile),"Host failure profile must be a fresh empty directory");
    const auto snapshot=rom::read_snapshot(rom_path);
    auto catalog=menu::hydrate(snapshot); require(bool(catalog),"Host failure catalog hydration failed");
    auto hydrated=game_audio::hydrate(snapshot); require(bool(hydrated),"Host failure audio hydration failed");
    std::array<audio::effects::Section,8> sections; audio::effects::Config effects;
    audio_ok(game_audio::native_startup_effects(hydrated.resources,sections,effects),"Host failure audio effects admission failed");
    if (mode==Mode::cave_player_reverb) install_authored_cave_music(hydrated.resources);
    if (mode==Mode::cave_intro_no_slot || mode==Mode::valley_intro_no_slot || mode==Mode::rainbow_intro_no_slot) {
        hydrated.resources.priorities[occupying_sound]=255;
        for (const unsigned cue : {15u,21u,39u,114u}) hydrated.resources.priorities[cue]=1;
    }
    if (mode==Mode::beach_movement_no_slot) {
        hydrated.resources.priorities[occupying_sound]=255;
        for (const unsigned cue : {0x2bu,0x2du,0x22u}) hydrated.resources.priorities[cue]=1;
    }
    private_audio::Capture pcm; private_audio::Execution execution{snapshot,nullptr,{}};
    auto made_audio=game_audio::Session::create(std::move(hydrated.resources),effects,pcm.output(),execution.executor());
    require(bool(made_audio),"Host failure actual Audio Session creation failed");
    auto& audio_session=*made_audio.session;
    std::uint64_t tick=0; unsigned tasks=0;
    std::size_t captured_before_reuse=0;
    const auto audio_step=[&] {
        ++tick; audio_ok(audio_session.retrace(tick,tick*1000000000ull/60),"Host failure Audio retrace failed");
        audio_ok(audio_session.submit(),"Host failure owned PCM acceptance failed");
        audio::TaskView task;
        const auto built=audio_session.build(task);
        if (built!=audio::Error::none) {
            const auto diagnostic="Host failure actual Audio task build failed: error="+
                std::to_string(static_cast<int>(built))+" tick="+std::to_string(tick)+
                " task="+std::to_string(task.token.serial)+" bytes="+std::to_string(task.command_bytes)+
                " state="+std::to_string(static_cast<int>(audio_session.state()))+
                " lease="+std::to_string(audio_session.service().has_lease());
            // A live native owner deliberately terminates if failed Audio
            // prevents its real retirement. Preserve the typed cause first.
            std::cerr<<diagnostic<<std::endl;
            throw std::runtime_error(diagnostic);
        }
        if (task.token.serial) { private_audio::execute(audio_session,execution,task); ++tasks; }
        return task;
    };
    const bool audio_cancel=mode==Mode::tunnel_cancel || mode==Mode::rainbow_cancel;
    if (audio_cancel) {
        // Warm up silent actual RSP/PCM before any course is allowed to issue
        // audio commands. Keep the next completed block in its producer lease.
        for (unsigned n=0;n<8 && !audio_session.accepted_frames();++n) audio_step();
        require(tasks>=2 && pcm.used && audio_session.service().has_lease(),
            "Audio cancellation fixture omitted actual RSP work and completed PCM");
    }
    const auto fail_audio=[&] {
        const auto accepted=audio_session.accepted_frames();
        // Exhaust the real capture's remaining space so its next submit
        // fails on the retained PCM. Do not manufacture a Session terminal.
        pcm.samples.resize(pcm.used);
        ++tick;
        audio_ok(audio_session.retrace(tick,tick*1000000000ull/60),"Audio failure fixture retrace failed");
        require(audio_session.submit()==audio::Error::output_failed &&
            audio_session.state()==game_audio::Session::State::failed &&
            audio_session.error()==audio::Error::output_failed && audio_session.service().has_lease() &&
            audio_session.accepted_frames()==accepted,
            "Capture rejection did not terminally fail the real Audio Session with its lease intact");
    };
    game::State state(profile); require(state.initialize(1),"Host failure fresh State initialization failed");
    game_input::Service input; game_input::HostFrame ports{};
    ports[0].connection=game_input::Connection::present; ports[0].identity=1;
    require(input.start(ports)==game_input::Error::none,"Host failure software Input initialization failed");
    state.select_controller(input.snapshot());
    host::GtlClock clock({1,1,2,true,0});
    auto made_manager=application::Manager::create(snapshot,state,input,audio_session,clock,*catalog.catalog);
    require(bool(made_manager),made_manager.message.data());
    auto& manager=*made_manager.manager;
    application::Photos photos(snapshot,*state.save()); world::ModuleState module;
    if (mode==Mode::rainbow_failure || mode==Mode::rainbow_intro_no_slot ||
            mode==Mode::rainbow_intro_reuse || mode==Mode::rainbow_intro_late_reuse || mode==Mode::rainbow_ending_reuse) {
        // A component entry inherits the live main sequence from the launch menu.
        audio_ok(audio_session.bgm_volume(0,0x7f00),"Main music baseline volume failed");
        audio_ok(audio_session.play_song(0,0x17),"Main music baseline request failed");
        std::uint32_t tempo=0;
        for (unsigned n=0;n<120 && !tempo;++n) {
            audio_step();
            audio_ok(audio_session.get_bgm_tempo(0,tempo),"Main music baseline tempo query failed");
        }
        require(tempo && tasks && audio_session.accepted_frames(),
            "Main music baseline did not acknowledge real bound sequence/RSP/PCM");
        std::cout<<"component_API_authored_preceding_menu_song=23 bound_tempo="<<tempo
            <<" actual_audio_RSP_tasks="<<tasks
            <<" accepted_PCM_frames="<<audio_session.accepted_frames()
            <<" earned_Root_campaign=not_claimed\n";
    }
    if (mode==Mode::tunnel_cancel) {
        auto made=tunnel::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        audio_cancellation(*made.lifecycle,photos,audio_session,terminal_audio,fail_audio);
    } else if (mode==Mode::rainbow_cancel) {
        auto made=rainbow::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        audio_cancellation(*made.lifecycle,photos,audio_session,terminal_audio,fail_audio);
    } else if (mode==Mode::cave_player_reverb) {
        cave_player_reverb(snapshot,manager,state,input,audio_session,clock,photos,module,audio_step);
    } else if (mode==Mode::valley_prehost_cancel) {
        valley_prehost_cancel(snapshot,manager,state,input,audio_session,clock,photos,module);
    } else if (mode==Mode::valley_intro_skip) {
        intro_skip<valley::Lifecycle>("Valley",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::cave_intro_skip) {
        intro_skip<cave::Lifecycle>("Cave",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::volcano_intro_skip) {
        intro_skip<volcano::Lifecycle>("Volcano",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::river_intro_skip) {
        intro_skip<river::Lifecycle>("River",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::cave_intro_no_slot) {
        intro_skip<cave::Lifecycle,true>("Cave",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::valley_intro_no_slot) {
        intro_skip<valley::Lifecycle,true>("Valley",snapshot,manager,state,input,audio_session,clock,photos,module,ports,audio_step);
    } else if (mode==Mode::rainbow_intro_no_slot) {
        rainbow_intro_slot_pressure(snapshot,manager,state,input,audio_session,clock,photos,module,audio_step);
    } else if (mode==Mode::beach_movement_no_slot || mode==Mode::beach_movement_reuse) {
        beach_movement(snapshot,state,input,audio_session,pcm,audio_step,mode==Mode::beach_movement_no_slot);
    } else if (mode==Mode::tunnel_intro_reuse) {
        auto made=tunnel::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,false);
    } else if (mode==Mode::river_intro_reuse) {
        auto made=river::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,false);
    } else if (mode==Mode::rainbow_intro_reuse || mode==Mode::rainbow_intro_late_reuse) {
        auto made=rainbow::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,mode==Mode::rainbow_intro_late_reuse);
    } else if (mode==Mode::volcano_intro_reuse) {
        auto made=volcano::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,false);
    } else if (mode==Mode::cave_intro_reuse || mode==Mode::cave_intro_late_reuse) {
        auto made=cave::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,mode==Mode::cave_intro_late_reuse);
    } else if (mode==Mode::valley_intro_reuse) {
        auto made=valley::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        intro_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,false);
    } else if (mode==Mode::cave_movement_volume || mode==Mode::cave_movement_stop) {
        auto made=cave::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        movement_request_reuse(*made.lifecycle,audio_session,pcm,audio_step,mode==Mode::cave_movement_volume);
    } else if (mode==Mode::valley_movement_volume || mode==Mode::valley_movement_stop) {
        auto made=valley::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        movement_request_reuse(*made.lifecycle,audio_session,pcm,audio_step,mode==Mode::valley_movement_volume);
    } else if (mode==Mode::cave_ending_reuse) {
        require(!state.save()->set_player_flag(5,true),"Cave ending RAM Dash fixture failed");
        auto made=cave::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
    } else if (mode==Mode::tunnel_ending_reuse || mode==Mode::tunnel_movement_volume ||
            mode==Mode::tunnel_movement_stop || mode==Mode::tunnel_cutscene_reuse) {
        if (mode==Mode::tunnel_ending_reuse)
            require(!state.save()->set_player_flag(5,true),"Tunnel ending RAM Dash fixture failed");
        auto made=tunnel::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        if (mode==Mode::tunnel_ending_reuse)
            captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
        else if (mode==Mode::tunnel_cutscene_reuse)
            cutscene_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
        else
            regional_movement_request_reuse(*made.lifecycle,audio_session,pcm,audio_step,mode==Mode::tunnel_movement_volume);
    } else if (mode==Mode::volcano_movement_volume || mode==Mode::volcano_movement_stop || mode==Mode::volcano_ending_reuse) {
        if (mode==Mode::volcano_ending_reuse)
            require(!state.save()->set_player_flag(5,true) && !state.save()->set_player_flag(1,true),
                "Volcano ending RAM Dash/Pester fixture failed");
        auto made=volcano::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        if (mode==Mode::volcano_ending_reuse)
            captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
        else
            regional_movement_request_reuse(*made.lifecycle,audio_session,pcm,audio_step,mode==Mode::volcano_movement_volume);
    } else if (mode==Mode::dash_release_reuse || mode==Mode::dash_forced_reuse) {
        require(!state.save()->set_player_flag(5,true),"River Dash availability fixture failed");
        auto made=river::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        dash_request_reuse(*made.lifecycle,input,ports,audio_session,audio_step,mode==Mode::dash_forced_reuse);
    } else if (mode==Mode::river_ending_reuse || mode==Mode::river_cutscene_reuse) {
        if (mode==Mode::river_ending_reuse)
            require(!state.save()->set_player_flag(5,true),"River ending RAM Dash fixture failed");
        auto made=river::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        if (mode==Mode::river_ending_reuse)
            captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
        else
            cutscene_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
    } else if (mode==Mode::valley_ending_reuse || mode==Mode::valley_cutscene_reuse) {
        if (mode==Mode::valley_ending_reuse)
            require(!state.save()->set_player_flag(5,true),"Valley ending RAM Dash fixture failed");
        auto made=valley::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
            course::EntryNativeProfile::hosted_canonical_image);
        require(bool(made),made.message.data());
        if (mode==Mode::valley_ending_reuse)
            captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
        else
            cutscene_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
    } else if (mode==Mode::rainbow_ending_reuse) {
        require(!state.save()->set_player_flag(5,true),"Rainbow ending RAM Dash fixture failed");
        auto made=rainbow::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true);
        require(bool(made),made.message.data());
        captured_before_reuse=rail_ending_request_reuse(*made.lifecycle,input,ports,audio_session,pcm,audio_step);
    } else if (mode==Mode::rainbow_failure) {
        rainbow_photo_failure(snapshot,manager,state,input,audio_session,clock,photos,module,audio_step);
    }
    else {
    auto made=tunnel::Lifecycle::create(snapshot,manager,state,input,audio_session,clock,photos,module,0,true,
        course::EntryNativeProfile::hosted_canonical_image);
    require(bool(made),made.message.data());
    auto& entry=*made.lifecycle;
    native(entry.resume(),entry.message());
    require(entry.pending_setup()!=nullptr,"Typed Tunnel entry did not request its real SceneSetup");
    native(entry.initialize_scene(),entry.message());
    auto* host=entry.native_host();
    require(entry.status()==course::LifecycleStatus::running && host && host->initialized() &&
        host->root() && host->root()->source().object,"Typed Host did not publish its actual initialized Player");
    const auto& source=host->root()->source();
    require(source.status==ISLE_GAME_OK && !source.failure[0] && host->error()==ISLE_GAME_OK,
        "Host fault fixture entered an already failed Source or component");
    IsleGameProcess* process=nullptr;
    native(isle_game_add_source_process(host->game(),source.object,player_source_host_failure,
        ISLE_GAME_SYNCHRONOUS,9,&process),"Actual Player checked-failure process registration failed");
    const auto updated=entry.update(1);
    const std::string diagnostic=host->message();
    require(updated==ISLE_GAME_EXECUTION_FAILURE && entry.error()==updated && host->error()==updated &&
        entry.status()==course::LifecycleStatus::failed && source.status==ISLE_GAME_INVALID_ARGUMENT &&
        isle_game_status(host->game())==ISLE_GAME_EXECUTION_FAILURE && !source.nonwaiting_call_frame &&
        diagnostic.find("player_source_host_failure")!=std::string::npos &&
        diagnostic.find("isle_game_object_metadata")!=std::string::npos && entry.message()==diagnostic &&
        !entry.result(),"Real typed update lost the checked C cause or fabricated a normal course result");
    // Production cancellation permits pending retirement. Service its actual
    // poll/join boundary; a single false service step is not a failed join.
    const auto cancelled=entry.cancel();
    require(cancelled==ISLE_GAME_OK || cancelled==ISLE_GAME_INVALID_STATE,
        "Failed typed Host rejected its cancellation request");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (!entry.scene_join_receipt().joined() && std::chrono::steady_clock::now()<deadline) {
        (void)entry.poll();
        if (entry.retire_scene()) break;
        std::this_thread::yield();
    }
    require(entry.entry_joined() && entry.scene_join_receipt().joined() && host->retired() &&
        !host->game() && !host->root() && !host->renderer() && host->error()==updated &&
        diagnostic==host->message() && diagnostic==entry.message() && !entry.result(),
        "Host retirement retained native storage or replaced its first diagnostic/result");
    native(entry.retire(),"Failed typed lifecycle retirement rejected");
    require(entry.status()==course::LifecycleStatus::retired && !entry.native_host() &&
        entry.entry_joined() && !entry.result(),"Retired typed lifecycle retained its Host or manufactured success");
    std::cout<<"typed_Tunnel_NativeHost_checked_C_failure=passed joined_retirement=passed first_error="
        <<diagnostic<<'\n';
    }
    native(manager.retire(),"Independent Manager did not retire after its typed borrower");
    require(input.stop().error==game_input::Error::none,"Host failure Input did not stop");
    if (terminal_audio) {
        made_manager.manager.reset();
        require(execution.machine && execution.borrowed && audio_session.service().has_lease() &&
            audio_session.stop()==audio::Error::output_failed && audio_session.poll_drain()==audio::Error::output_failed &&
            pcm.finishes==0 && pcm.polls==0,"Scene cancellation forgave the Audio fault or retired its owner's PCM");
        audio_ok(audio_session.abandon_pcm(),"Failed Audio owner could not abandon completed PCM");
        require(!audio_session.service().has_lease() && audio_session.state()==game_audio::Session::State::failed &&
            audio_session.error()==audio::Error::output_failed,"Audio abort healed the original capture failure");
        made_audio.session.reset();
        require(!execution.machine && !execution.borrowed && pcm.finishes==0 && pcm.polls==0,
            "Audio abort retained the real executor or falsely drained the endpoint");
        std::cout<<"terminal_Audio_owner_PCM_abandoned_RSP_retired=passed endpoint_drain=not_attempted\n";
        return;
    }
    audio_ok(audio_session.stop(),"Host failure Audio stop request failed");
    for (unsigned n=0;n<240 && audio_session.state()!=game_audio::Session::State::draining;++n) {
        audio_step();
    }
    require(audio_session.state()==game_audio::Session::State::draining &&
        audio_session.service().voices_retired(),"Host failure Audio graph did not retire");
    audio_ok(audio_session.poll_drain(),"Host failure PCM first drain failed");
    audio_ok(audio_session.poll_drain(),"Host failure PCM final drain failed");
    require(audio_session.state()==game_audio::Session::State::drained &&
        !audio_session.service().has_lease() && audio_session.accepted_frames()*2==captured_before_reuse+pcm.used,
        "Host failure Audio retirement lost its actual output ownership");
    std::cout<<"independent_Manager_Input_Audio_retirement=passed actual_audio_RSP_tasks="<<tasks
        <<" Manager_route_earned_progress_course_completion_display_Original_Windows11=not_claimed\n";
}
}
int main(int argc,char** argv) {
    const std::string_view selection=argc==4 ? argv[3] : "";
    Mode mode=Mode::tunnel_failure;
    bool terminal_audio=false;
    if (argc==4 && selection=="cave-player-reverb") mode=Mode::cave_player_reverb;
    else if (argc==4 && selection=="valley-prehost-cancel") mode=Mode::valley_prehost_cancel;
    else if (argc==4 && selection=="valley-intro-skip") mode=Mode::valley_intro_skip;
    else if (argc==4 && selection=="cave-intro-skip") mode=Mode::cave_intro_skip;
    else if (argc==4 && selection=="volcano-intro-skip") mode=Mode::volcano_intro_skip;
    else if (argc==4 && selection=="river-intro-skip") mode=Mode::river_intro_skip;
    else if (argc==4 && selection=="cave-intro-no-slot") mode=Mode::cave_intro_no_slot;
    else if (argc==4 && selection=="valley-intro-no-slot") mode=Mode::valley_intro_no_slot;
    else if (argc==4 && selection=="rainbow-intro-no-slot") mode=Mode::rainbow_intro_no_slot;
    else if (argc==4 && selection=="beach-movement-no-slot") mode=Mode::beach_movement_no_slot;
    else if (argc==4 && selection=="beach-movement-reuse") mode=Mode::beach_movement_reuse;
    else if (argc==4 && selection=="tunnel-intro-reuse") mode=Mode::tunnel_intro_reuse;
    else if (argc==4 && selection=="river-intro-reuse") mode=Mode::river_intro_reuse;
    else if (argc==4 && selection=="rainbow-intro-reuse") mode=Mode::rainbow_intro_reuse;
    else if (argc==4 && selection=="rainbow-intro-late-reuse") mode=Mode::rainbow_intro_late_reuse;
    else if (argc==4 && selection=="volcano-intro-reuse") mode=Mode::volcano_intro_reuse;
    else if (argc==4 && selection=="cave-intro-reuse") mode=Mode::cave_intro_reuse;
    else if (argc==4 && selection=="cave-intro-late-reuse") mode=Mode::cave_intro_late_reuse;
    else if (argc==4 && selection=="valley-intro-reuse") mode=Mode::valley_intro_reuse;
    else if (argc==4 && selection=="cave-movement-volume") mode=Mode::cave_movement_volume;
    else if (argc==4 && selection=="cave-movement-stop") mode=Mode::cave_movement_stop;
    else if (argc==4 && selection=="valley-movement-volume") mode=Mode::valley_movement_volume;
    else if (argc==4 && selection=="valley-movement-stop") mode=Mode::valley_movement_stop;
    else if (argc==4 && selection=="cave-ending-reuse") mode=Mode::cave_ending_reuse;
    else if (argc==4 && selection=="tunnel-ending-reuse") mode=Mode::tunnel_ending_reuse;
    else if (argc==4 && selection=="tunnel-movement-volume") mode=Mode::tunnel_movement_volume;
    else if (argc==4 && selection=="tunnel-movement-stop") mode=Mode::tunnel_movement_stop;
    else if (argc==4 && selection=="volcano-movement-volume") mode=Mode::volcano_movement_volume;
    else if (argc==4 && selection=="volcano-movement-stop") mode=Mode::volcano_movement_stop;
    else if (argc==4 && selection=="volcano-ending-reuse") mode=Mode::volcano_ending_reuse;
    else if (argc==4 && selection=="tunnel-cutscene-reuse") mode=Mode::tunnel_cutscene_reuse;
    else if (argc==4 && selection=="river-ending-reuse") mode=Mode::river_ending_reuse;
    else if (argc==4 && selection=="river-cutscene-reuse") mode=Mode::river_cutscene_reuse;
    else if (argc==4 && selection=="valley-ending-reuse") mode=Mode::valley_ending_reuse;
    else if (argc==4 && selection=="valley-cutscene-reuse") mode=Mode::valley_cutscene_reuse;
    else if (argc==4 && selection=="rainbow-ending-reuse") mode=Mode::rainbow_ending_reuse;
    else if (argc==4 && selection=="dash-release-reuse") mode=Mode::dash_release_reuse;
    else if (argc==4 && selection=="dash-forced-reuse") mode=Mode::dash_forced_reuse;
    else if (argc==4 && selection=="rainbow-photo-camera") mode=Mode::rainbow_failure;
    else if (argc==4 && (selection=="tunnel-cancel" || selection=="rainbow-cancel" ||
            selection=="tunnel-terminal-audio" || selection=="rainbow-terminal-audio")) {
        mode=selection.starts_with("tunnel-")?Mode::tunnel_cancel:Mode::rainbow_cancel;
        terminal_audio=selection.ends_with("-terminal-audio");
    } else if (argc!=3) {
        std::cerr<<"usage: native-host-failure-rom-smoke PRIVATE_ROM EMPTY_PRIVATE_PROFILE "
            <<"[rainbow-photo-camera|cave-player-reverb|valley-prehost-cancel|valley-intro-skip|cave-intro-skip|"
            <<"volcano-intro-skip|river-intro-skip|cave-intro-no-slot|valley-intro-no-slot|rainbow-intro-no-slot|"
            <<"beach-movement-no-slot|beach-movement-reuse|"
            <<"tunnel-intro-reuse|river-intro-reuse|rainbow-intro-reuse|rainbow-intro-late-reuse|"
            <<"volcano-intro-reuse|cave-intro-reuse|cave-intro-late-reuse|valley-intro-reuse|"
            <<"cave-movement-volume|cave-movement-stop|valley-movement-volume|valley-movement-stop|cave-ending-reuse|"
            <<"tunnel-ending-reuse|tunnel-movement-volume|tunnel-movement-stop|tunnel-cutscene-reuse|"
            <<"volcano-movement-volume|volcano-movement-stop|volcano-ending-reuse|"
            <<"river-ending-reuse|river-cutscene-reuse|valley-ending-reuse|valley-cutscene-reuse|rainbow-ending-reuse|"
            <<"dash-release-reuse|dash-forced-reuse|tunnel-cancel|rainbow-cancel|tunnel-terminal-audio|rainbow-terminal-audio]\n";
        return 1;
    }
    try { run(argv[1],argv[2],mode,terminal_audio); return 0; }
    catch (const std::exception& error) { std::cerr<<"native-host-failure-rom-smoke: "<<error.what()<<'\n'; return 1; }
}
