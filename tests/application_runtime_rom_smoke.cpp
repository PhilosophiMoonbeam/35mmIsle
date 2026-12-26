// Explicit private-ROM consumer of the actual application Runtime. Never a
// ROM-free CTest, installed executable, Source-text test or alternate game loop.
// Original Manager results alone select entries; owned input never injects routes.
// The diagnostic-disabled Host supplies NO controller; SoftwareController below
// is a separate, explicitly owned acquisition through the real Input Service.
// CLI modes: ingress, course, campaign-lapras, native0..native6[-oak-cancel], native2-apple,
// native2-music follows native2 through Volcano's music restoration, then cancels.
// native6-retry-stop is a separate authored-access Retry and held-frame stop case.
// Preserved-input private modes: campaign-resume-{river,volcano} INPUT_PROFILE_DIRECTORY
// perform one legally unlocked ride; River additionally requires its missing objective.
// native5-empty, menus and credits17..credits19. Photographed courses normally
// continue through actual Camera9/Photo15/Oak Save/Original Title8 and cold reopen.
// NativeN authors access/gear only; native2-apple authors Apple-only access,
// never natural progression. Roll photographs and Reports remain genuine Source.
// Fresh campaign branches to the public ControlDeck consumer before diagnostics.
// Resume modes copy preserved input and start a new diagnostic scheduling epoch;
// inherited campaign progress is never fresh-profile or newly earned evidence.
// Oak-cancel preserves mid-print retirement; Native5-empty preserves Source13.
// beach-magikarp-local-copy is a direct native-admission regression fixture,
// NOT gameplay, campaign progress, opaque-case diagnosis or qualification.
// Exit0 requires the entire selected scenario; exit1 is any failure.
// Each run predeclares bounded artifacts in its new owned proof root.
#include "application_runtime.hpp"
#include "actor_owner.hpp"
#include "native_public_campaign.hpp"
#include "camera_check_source.h"
#include "canonical_frame_capture.hpp"
#include "captured_photo_identity.hpp"
#include "campaign_photo_batch.hpp"
#include "native_campaign_policy.hpp"
#include "campaign_saved_profile.hpp"
#include "credits_worker_native.hpp"
#include "game_host.hpp"
#include "game_audio_driver.hpp"
#include "host_progress.hpp"
#include "new_game_scene.hpp"
#include "oaks_lab_scene.hpp"
#include "player_source.h"
#include "post_course_scene.hpp"
#include "post_course_window.hpp"
#include "player_photo_source.h"
#include "river_scene.hpp"
#include "player_photo.hpp"
#include "player_ui_source.h"
#include "startup_runtime.hpp"
#include "post_course_probe_inputs.hpp"
#include "post_course_scene_probe.hpp"
#include "native_course_probe.hpp"
#include "native_river_photo_puzzle.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
namespace app = isle::application;
namespace g = isle::game_host;
namespace h = isle::host;
namespace in = isle::game_input;
namespace startup = isle::startup;
using Time = std::chrono::steady_clock;
constexpr std::uint16_t button_a = 0x8000, button_b = 0x4000, button_z = 0x2000, button_start = 0x1000;
enum class Mode { ingress, course, native_course, beach_magikarp_local_copy, menus, credits17, credits18, credits19 };
bool menu_mode(Mode mode) noexcept { return mode>=Mode::menus; }
std::int32_t credit_argument(Mode mode) noexcept {
    return mode==Mode::credits17?17:mode==Mode::credits18?18:mode==Mode::credits19?19:0;
}
std::uint32_t menu_target(Mode mode) noexcept {
    const auto credit=credit_argument(mode);
    // End24/Gallery23 and Credits20 have no discovered producer in the pinned
    // Original Root; their separate APIs are not fabricated menu selections.
    return credit?std::uint32_t{1}<<(credit-12):0x7u;
}
constexpr std::array<const char*,3> course_captures{{
    "canonical-beach-tutorial-frame.ppm", "canonical-beach-course-frame.ppm", "canonical-beach-outro-frame.ppm"}};
constexpr std::array<const char*,4> post_captures{{
    "canonical-camera-check-frame.ppm","canonical-camera-marked-frame.ppm",
    "canonical-photo-assessment-frame.ppm","canonical-photo-report-frame.ppm"}};
constexpr std::size_t scene_count = 5;
constexpr std::array<const char*,scene_count> scene_names{{"Boot","Title","Name","Oak","Beach"}};
constexpr std::array<const char*,6> captures{{
    "canonical-logo-frame.ppm", "canonical-title-frame.ppm", "canonical-menu-frame.ppm",
    "canonical-name-frame.ppm", "canonical-oak-frame.ppm", "canonical-beach-frame.ppm"}};
constexpr std::array<IsleApplicationEntryOperation,scene_count> operations{{
    ISLE_APPLICATION_ENTRY_BOOT, ISLE_APPLICATION_ENTRY_TITLE, ISLE_APPLICATION_ENTRY_NAME,
    ISLE_APPLICATION_ENTRY_OAKS_LAB, ISLE_APPLICATION_ENTRY_BEACH}};
void require(bool value,const char* reason) { if (!value) throw std::runtime_error(reason); }
struct SoftwareController {
    std::uint16_t buttons = 0;
    std::int8_t stick_x = 0,stick_y = 0;
    in::HostFrame sample() const noexcept {
        in::HostFrame result{};
        result[0] = {in::Connection::present,
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this)),0,buttons,stick_x,stick_y};
        return result;
    }
};
struct CourseEvidence {
    std::array<bool,course_captures.size()> captured{};
    std::array<std::uint64_t,5> phases{}; // Actual intro/tutorial/travel/outro/retirement observations.
    std::uint64_t source_rows=0,shutter_presses=0,movement_changes=0,stick_updates=0;
    int photos=0,qualifying_photos=0;
    std::uint64_t drive_calls=0,gate_running=0,gate_intro=0,gate_controls=0,gate_outro=0;
    std::uint64_t focus_present=0,focus_subject=0,focus_qualified=0,zoom_ready=0,shutter_ready=0;
    int last_direction=0,last_zoom_target=0,last_cooldown=0,last_input_disabled=0,last_controls=0,last_focus_id=0;
    std::uint32_t last_source_buttons=0;
    bool tutorial_seen=false,tutorial_input_released=false;
    bool tutorial_followup_seen=false,tutorial_followup_cleared=false,tutorial_stick_after_message=false;
    bool intro_seen=false,intro_finished=false,outro_seen=false,retiring_seen=false;
    bool ending_cart_wait_seen=false,ending_cart_terminal_seen=false,ending_sound_seen=false;
    bool post_scene_verified=false,qualified=false;
    std::uint64_t next_serial=0;
    IsleApplicationEntryOperation next_operation=ISLE_APPLICATION_ENTRY_BOOT;
    std::uint32_t next_argument=0;
    std::uint64_t retirement_callbacks=0,retired_entry_serial=0;
    std::int32_t retired_input_scene=0,retired_output_scene=0,retired_result=0,retired_end_reason=0;
    bool retired_player_detached=false,retired_music_detached=false,retired_graphics_closed=false;
    bool retired_source_domain_closed=false,retired_ending_closed=false;
};
struct PostEvidence {
    std::array<bool,4> captured{};
    std::array<std::uint64_t,2> serial{},updates{},frames{},presentations{},retirements{};
    std::array<std::int32_t,2> results{};
    std::array<bool,2> joined{};
    std::uint64_t rows=0,oak_serial=0;
    std::uint64_t oak_retirements=0;
    bool oak_joined=false;
    std::uint32_t credits_argument=18;
    int marked=0,scored=0;
    std::size_t batch_count=0,batch_marked=0,batch_selected=0,batch_reported=0;
    std::size_t batch_assessed=0,batch_retained=0;
    std::uint32_t assessment_mask=0;
    int report_before=0,report_after=0;
    std::int64_t score_before=0,score_after=0;
    int stage=0,camera_e4=-1,camera_e8=-1,camera_ec=-1,camera_f0=0,slot=-1,live_marked=0;
    int photo_cursor=-1,marked_roll=-1,marked_species=0,selected_roll=-1,selected_species=0,report_slot=-1;
    std::uint64_t marked_revision=0,selected_revision=0,marked_digest=0,selected_digest=0,report_digest=0;
    std::uint32_t selected_score=0;
    unsigned assessment_progress=0;
    int phase=4,skip=0,scene_status=0,source_status=0,source_current=-1,source_pressed=-1;
    int summary_width=0,summary_height=0;
    int photo_x=0,photo_y=0,photo_attr=-1;
    std::uint64_t summary_serial=0,initial_element_serial=0,last_retrace=0;
    std::array<std::uint64_t,4> ready_update{},ready_retrace{},frame_floor{},capture_frame{},capture_presentation{};
    std::array<std::uint64_t,4> ready_ack_serial{},ready_ack_polls{};
    std::array<int,4> ready_ack_line{};
    std::uint64_t intro_ack_serial=0,save_ack_serial=0,final_ack_serial=0;
    bool save_ack_requested=false,save_ack_consumed=false,save_ack_released=false;
    bool intro_prompt_seen=false,intro_presented=false,intro_ack_requested=false,intro_ack_consumed=false;
    bool retired_element_seen=false;
    bool filter_seen=false,filter_unwound=false,menu_reset=false,menu_refreshed=false,confirmation_seen=false;
    bool selected_identity=false,report_identity=false,assessment_identity=false,summary_seen=false,summary_visible=false;
    bool retained_old_confirmed_a=false;
    std::uint16_t requested_buttons=0,published_buttons=0,published_pad=0,published_released=0;
    std::int8_t requested_y=0,published_y=0;
    unsigned pulse=0;
    bool returned=false;
    bool natural_empty=false,empty_reports_unchanged=false;
    bool oak_presented=false;
    std::uint64_t oak_frames=0,oak_presentations=0,oak_updates=0;
    bool oak_saved=false,oak_exit_observed=false,title_presented=false,credits_joined=false,cold_profile=false;
    bool credits_visible=false;
    bool title_picture=false;
    std::uint64_t save_generation_before=0,save_generation=0,credits_serial=0,title_serial=0;
    std::uint64_t credits_updates=0,credits_frames=0,credits_presentations=0,title_updates=0,title_frames=0,title_presentations=0;
    std::int32_t oak_result=-1,credits_result=-1,oak_phase=-1,oak_slot=-1,title_state=-1;
    std::uint64_t title_retirements=0;
    std::int32_t title_result=-1;
    isle::save::GameSnapshot committed{};
};
struct MagikarpCopyEvidence {
    bool attempted=false,local_definition=false,proven=false;
    IsleGameResult fence=ISLE_GAME_INVALID_STATE,context=ISLE_GAME_INVALID_STATE;
    IsleGameResult current_block=ISLE_GAME_INVALID_STATE,add_one=ISLE_GAME_INVALID_STATE;
    IsleGameResult model=ISLE_GAME_INVALID_STATE,factory_position=ISLE_GAME_INVALID_STATE;
    IsleGameResult trigger_model=ISLE_GAME_INVALID_STATE,trigger_position=ISLE_GAME_INVALID_STATE;
    std::array<IsleGameResult,3> postcopy{{ISLE_GAME_INVALID_STATE,ISLE_GAME_INVALID_STATE,ISLE_GAME_INVALID_STATE}};
    IsleGameResult position=ISLE_GAME_INVALID_STATE;
    std::size_t block_index=0;
    IsleGameVec3 initial_position{},trigger_root{},final_position{};
    IsleGameModelTransform placement{};
};
struct RainbowRetryEvidence {
    struct Entry {
        std::uint64_t serial=0,updates=0,frame_floor=0,presented=0;
        bool intro=false,controls=false;
    };
    std::array<Entry,2> entry{};
    std::uint64_t retirements=0,held_frame=0;
    std::int32_t result=-1;
    bool requested=false,detached=false,fresh_detector=false;
};
struct Evidence {
    Mode mode=Mode::ingress;
    CourseEvidence course;
    PostEvidence post;
    MagikarpCopyEvidence magikarp_copy;
    isle::private_post_course::Probe* menu_probe=nullptr;
    std::array<char,512> menu_failure{};
    std::uint64_t menu_entries=0,menu_updates=0,menu_frames=0,menu_presentations=0;
    std::uint32_t menu_qualified=0;
    bool authored_menu_inputs=false;
    isle::private_course::Probe* course_probe=nullptr;
    std::int32_t requested_course=0;
    bool empty_course=false;
    bool returned_oak_cancel=false;
    bool campaign_first_unlock=false,full_campaign=false,unseeded_profile=false;
    const isle::private_campaign::SavedProfileInput* saved_input=nullptr;
    bool resume_one=false,boot_loaded_input=false,initial_continue=false,source_unchanged=false;
    bool resume_river=false,resume_volcano=false;
    std::int32_t resume_explicit_course=-1;
    isle::private_campaign::RiverPhotoObjective river_objective=isle::private_campaign::RiverPhotoObjective::none;
    std::int32_t river_source_score=0;
    std::uint64_t river_capture_digest=0;
    unsigned river_report_stages=0;
    std::array<int,3> river_gear_flags{{-1,-1,-1}};
    std::string source_failure;
    std::uint64_t initial_title_serial=0,initial_title_retirements=0;
    std::int32_t initial_title_result=-1;
    std::uint32_t initial_title_notices=0;
    std::uint64_t initial_oak_serial=0,initial_oak_retirements=0;
    std::int32_t initial_oak_result=-1;
    std::uint64_t new_published_reports=0,new_retained_assessments=0;
    bool campaign_retained=false,retained_save_verified=false,retained_qualified=false;
    bool campaign_empty=false,empty_save_verified=false,empty_qualified=false;
    std::uint64_t empty_suppressed_a=0;
    int retained_first_reports=0;
    std::int64_t retained_first_score=0;
    std::uint64_t retained_first_generation=0;
    std::uint64_t campaign_trips=0,campaign_updates=0,campaign_frames=0,campaign_presentations=0;
    bool campaign_complete=false;
    int natural_unlocked=-1,natural_known=-1;
    isle::private_course::CaptureGoal capture_goal=isle::private_course::CaptureGoal::photographs;
    const isle::save::GameSession* apple_profile=nullptr;
    std::array<int,5> apple_gear_flags{{-1,-1,-1,-1,-1}};
    std::array<std::int32_t,2> apple_source_scores{};
    // Per species5/6: selected1, assessed2, published4, exact acknowledged Save8.
    std::array<unsigned,2> apple_report_stages{};
    int lapras_entry_gear=-1;
    std::int32_t lapras_source_score=0;
    unsigned lapras_report_stages=0;
    std::uint64_t course_updates=0,course_frames=0,course_presentations=0;
    bool authored_course_profile=false,course_api_completed=false;
    bool volcano_music_only=false,volcano_music_cancel=false;
    std::uint64_t volcano_restored_update=0,volcano_request_epoch=0,volcano_control_epoch=0,volcano_synthesis_epoch=0;
    std::uint64_t volcano_pcm_floor=0,volcano_pcm_after_synthesis=0;
    bool native_fail_live=false,native_failure_triggered=false;
    RainbowRetryEvidence rainbow_retry;
    std::uint64_t native_failure_entry=0;
    IsleGameResult close_runtime_error=ISLE_GAME_OK;
    bool close_clock_failed=false;
    std::array<std::uint64_t,scene_count> updates{},frames{},presentations{};
    std::array<bool,6> captured{};
    std::uint64_t entries = 0,read_requests = 0,read_completions = 0,read_skips = 0,publication_acknowledgements = 0;
    std::uint64_t released_frames = 0,declined_frames = 0,coalesced_ticks = 0,dropped_retraces = 0;
    std::uint64_t input_hold_ticks = 0,input_hold_audio = 0,frame_hold_ticks = 0,frame_hold_audio = 0;
    std::uint64_t beach_camera_changes = 0,submissions = 0,terminals = 0,accepted_pcm = 0;
    bool disabled_metadata = false,cold_stop = false,blocked_claim = false,resumed_claim = false;
    bool boot_wait = false,boot_complete = false,menu_result = false,name_confirming = false,name_confirmed = false;
    bool oak_result = false,frame_hold = false,stop_while_held = false,native_retired = false,input_stopped = false;
    bool audio_drained = false,host_released = false,main_music = false;
    bool audio_retired=false;
    bool native_retirement_deadline = false;
};
struct MagikarpCopyCall {
    MagikarpCopyEvidence* evidence;
    IsleBeachLifecycleSource* source=nullptr;
    IsleBeachLifecycleBlock* block=nullptr;
    IsleGameObject* object=nullptr;
    IsleGameModel* model=nullptr;
    IsleGameModel* trigger_model=nullptr;
};
// This entire C-fenced callback has only trivial automatic records. A native
// Source fault may longjmp through it; assertions and C++ owners stay outside.
void add_magikarp_local_copy(IslePlayerSource* player,void* user) {
    auto* call=static_cast<MagikarpCopyCall*>(user);
    auto* evidence=call->evidence;
    evidence->context=isle_beach_lifecycle_native_context(player->object,&call->source);
    if(evidence->context!=ISLE_GAME_OK || !call->source)return;
    evidence->current_block=isle_beach_lifecycle_native_current_block(call->source,&call->block);
    if(evidence->current_block!=ISLE_GAME_OK || !call->block)return;
    IsleBeachLifecyclePokemonDef definition=call->source->magikarp;
    evidence->local_definition=&definition!=&call->source->magikarp;
    // Exact written subset of Original beach55C110's automatic spawn. No
    // behavior/path, fabricated factory identity, profile, gear or RNG stores.
    IsleBeachLifecycleSpawn spawn;
    spawn.id=129;
    spawn.translation={0,0,0};
    spawn.euler={0,0,0};
    spawn.scale={1,1,1};
    evidence->add_one=isle_beach_lifecycle_native_add_one(
        call->source,call->block,call->block,&spawn,&definition,&call->object);
    if(evidence->add_one!=ISLE_GAME_OK || !call->object)return;
    evidence->model=isle_beach_lifecycle_native_model(call->source,call->object,&call->model);
    if(evidence->model!=ISLE_GAME_OK || !call->model)return;
    evidence->factory_position=isle_beach_lifecycle_native_model_position(call->source,call->model,1,&evidence->initial_position);
    if(evidence->factory_position!=ISLE_GAME_OK)return;
    // Original's post-factory DObj-root to AUX placement copy, through the real
    // retained Player trigger and native model APIs, not authored coordinates.
    evidence->trigger_model=isle_beach_lifecycle_native_model(call->source,player->object,&call->trigger_model);
    if(evidence->trigger_model!=ISLE_GAME_OK || !call->trigger_model)return;
    evidence->trigger_position=isle_beach_lifecycle_native_model_position(
        call->source,call->trigger_model,0,&evidence->trigger_root);
    if(evidence->trigger_position!=ISLE_GAME_OK)return;
    evidence->postcopy[0]=isle_beach_lifecycle_native_set_position_component(
        call->source,call->model,0,evidence->trigger_root.x);
    if(evidence->postcopy[0]!=ISLE_GAME_OK)return;
    evidence->postcopy[1]=isle_beach_lifecycle_native_set_position_component(
        call->source,call->model,1,evidence->trigger_root.y);
    if(evidence->postcopy[1]!=ISLE_GAME_OK)return;
    evidence->postcopy[2]=isle_beach_lifecycle_native_set_position_component(
        call->source,call->model,2,evidence->trigger_root.z);
    if(evidence->postcopy[2]!=ISLE_GAME_OK)return;
    evidence->position=isle_beach_lifecycle_native_model_position(call->source,call->model,1,&evidence->final_position);
}
void exercise_magikarp_local_copy(const isle::beach::Lifecycle& lifecycle,MagikarpCopyEvidence& evidence) {
    require(!evidence.attempted && !lifecycle.graphics_busy() &&
        lifecycle.status()==isle::beach::LifecycleStatus::running &&
        lifecycle.error()==ISLE_GAME_OK && lifecycle.source().status==ISLE_GAME_OK &&
        lifecycle.source().player,"local-copy regression requires the quiescent real running Beach");
    evidence.attempted=true;
    MagikarpCopyCall call{&evidence};
    evidence.fence=isle_player_source_call(lifecycle.source().player,add_magikarp_local_copy,&call);
    require(evidence.fence==ISLE_GAME_OK,"local-copy native spawn escaped through the Player Source failure fence");
    require(evidence.context==ISLE_GAME_OK && call.source==&lifecycle.source(),
        "local-copy native_context did not resolve the actual Runtime Beach Source");
    require(evidence.current_block==ISLE_GAME_OK && call.block && evidence.local_definition,
        "local-copy fixture did not use its actual current block and automatic descriptor copy");
    require(evidence.add_one==ISLE_GAME_OK,
        "Beach native_add_one rejected the Source-local Magikarp descriptor value copy");
    // The automatic definition is already out of scope here. All following
    // observations must still resolve the real returned actor/model lifetime.
    require(call.object && evidence.model==ISLE_GAME_OK && call.model &&
        evidence.factory_position==ISLE_GAME_OK && evidence.trigger_model==ISLE_GAME_OK &&
        evidence.trigger_position==ISLE_GAME_OK && evidence.postcopy[0]==ISLE_GAME_OK &&
        evidence.postcopy[1]==ISLE_GAME_OK && evidence.postcopy[2]==ISLE_GAME_OK &&
        evidence.position==ISLE_GAME_OK,
        "local-copy native factory/trigger model/postcopy did not complete");
    const auto* owner=lifecycle.actors();
    const auto* world=lifecycle.world_owner();
    require(owner && world && world->current() &&
        static_cast<const void*>(call.block)==world->current(),
        "local-copy factory did not use the actual current World block");
    const auto instance=owner->instance(call.object);
    const auto* actor=owner->source(instance);
    const auto membership=owner->membership(instance);
    require(instance && actor && actor->object==call.object && actor->id==129 &&
        actor->game==call.source->player->game && actor->baseBlock==world->current() &&
        owner->object(instance)==call.object && owner->native_model(instance)==call.model &&
        owner->registered(instance) && membership.logical && membership.registered &&
        !membership.retiring && !membership.joined,
        "local-copy factory bypassed actual Actor129/current-block/Owner membership");
    const auto& resources=lifecycle.actor_resources();
    const auto& definition=resources.definition(0x802cbff4u);
    require(definition.actor_id==call.source->magikarp.id &&
        definition.factory_identity==call.source->magikarp.initialize_identity &&
        definition.change_block_identity==call.source->magikarp.update_identity &&
        definition.remove_identity==call.source->magikarp.remove_identity &&
        definition.initialization<resources.initializations().size(),
        "local-copy descriptor differs from the actual immutable admitted resource tuple");
    const auto& initialization=resources.initializations()[definition.initialization];
    require(actor->initData==&initialization && actor->animSetup==&initialization.setup &&
        initialization.setup.initial_header<resources.headers().size() &&
        actor->animHeader==&resources.headers()[initialization.setup.initial_header] &&
        actor->stateProc,
        "local-copy Actor129 did not execute the complete admitted native factory");
    const IsleGameModelPlacement* placement=nullptr;
    require(isle_game_model_validate_binding(actor->game,call.object,call.model)==ISLE_GAME_OK &&
        isle_game_model_placement(actor->game,call.model,&placement)==ISLE_GAME_OK && placement &&
        placement->mode==ISLE_GAME_MODEL_PLACEMENT_RTS,
        "local-copy factory model lacks its canonical native placement binding");
    isle::world::GroundResult ground{};
    const IsleGameVec3 expected_position{0,world->ground_at(0,0,ground)?ground.height:0.0f,0};
    const IsleGameVec3 expected_scale{
        initialization.scale.x*.1f,initialization.scale.y*.1f,initialization.scale.z*.1f};
    const auto equal=[](IsleGameVec3 a,IsleGameVec3 b) {
        return a.x==b.x && a.y==b.y && a.z==b.z;
    };
    require(equal(evidence.initial_position,expected_position) &&
        equal(evidence.final_position,evidence.trigger_root) &&
        equal(placement->transform.position,evidence.trigger_root) &&
        equal(placement->transform.rotation,{0,0,0}) && equal(placement->transform.scale,expected_scale),
        "local-copy factory/postcopy changed canonical ground position, trigger root, Euler or initialization scale");
    require(lifecycle.error()==ISLE_GAME_OK && call.source->status==ISLE_GAME_OK &&
        call.source->player->status==ISLE_GAME_OK,
        "local-copy success left an actual native Source or Lifecycle failure");
    evidence.block_index=world->current()->index;
    evidence.placement=placement->transform;
    evidence.proven=true;
}
constexpr std::array<const char*,5> apple_gear_boundaries{{
    "entry","course_retirement","returned_Oak","acknowledged_Save","cold_reopen"}};
template<class Profile>
void observe_apple_gear(Evidence& evidence,const Profile& profile,std::size_t boundary) {
    if(evidence.capture_goal!=isle::private_course::CaptureGoal::apple_evolution)return;
    int flags=0;
    for(unsigned flag=0;flag<3;++flag) {
        const auto value=profile.player_flag(flag);
        require(bool(value),"native2-apple canonical gear flag observation unavailable");
        if(value.value)flags|=1<<flag;
    }
    evidence.apple_gear_flags[boundary]=flags;
    if(flags!=1)
        throw std::runtime_error(std::string("native2-apple requires canonical Apple0=true/Pester1=false/Flute2=false at ")+
            apple_gear_boundaries[boundary]+"; an awarded reward is never cleared");
}
bool continuous_campaign(const Evidence& e) noexcept {
    return e.full_campaign || e.campaign_retained || e.campaign_empty || e.saved_input;
}
bool post_course_mode(const Evidence& e) noexcept {
    return e.mode==Mode::course || (e.mode==Mode::native_course && !e.empty_course &&
        !e.volcano_music_only && !e.rainbow_retry.requested);
}
bool native_course_operation(IsleApplicationEntryOperation operation) noexcept {
    switch(operation) {
        case ISLE_APPLICATION_ENTRY_BEACH:case ISLE_APPLICATION_ENTRY_TUNNEL:
        case ISLE_APPLICATION_ENTRY_VOLCANO:case ISLE_APPLICATION_ENTRY_RIVER:
        case ISLE_APPLICATION_ENTRY_CAVE:case ISLE_APPLICATION_ENTRY_VALLEY:
        case ISLE_APPLICATION_ENTRY_RAINBOW:return true;
        default:return false;
    }
}
bool joined_post_scene(const app::SceneRetirementView& view,std::uint64_t serial,std::uint32_t argument) noexcept {
    if(!view.entry || !view.post)return false;
    const auto& post=*view.post;
    const auto result=post.result();
    return view.entry->serial==serial && view.entry->argument==argument && result && *result==view.source_result &&
        post.status()==isle::post_course::SceneStatus::retired && post.error()==ISLE_GAME_OK &&
        !post.graphics_busy() && !post.completed_frame() && !post.setup_pending() &&
        !post.source().domain && !post.source().game && !post.source().window && !post.source().replay;
}
// Synchronous borrowed inspection after real native/Photo retirement and the
// original post-omSetupScene return. Never retain pointers or reenter Runtime.
void observe_retirement(void* user,app::SceneRetirementView view) noexcept {
    auto& evidence=*static_cast<Evidence*>(user);
    auto& retry=evidence.rainbow_retry;
    if(retry.requested && retry.entry[0].serial && view.entry &&
        view.entry->serial>=retry.entry[0].serial) {
        ++retry.retirements;
        if(view.entry->serial==retry.entry[0].serial && retry.retirements==1 && view.rainbow &&
            view.entry->operation==ISLE_APPLICATION_ENTRY_RAINBOW && view.entry->argument==6) {
            retry.result=view.source_result;
            const auto& owner=*view.rainbow;
            const auto& s=owner.source();
            const auto& a=owner.actors_source();
            retry.detached=view.source_result==6 && owner.result()==6 && s.input_scene==6 &&
                s.output_scene==6 && s.rainbow_endLevelReason==6 &&
                owner.status()==isle::rainbow::LifecycleStatus::retired && owner.error()==ISLE_GAME_OK &&
                s.status==ISLE_GAME_OK && s.completed && !s.running && s.scene_requested &&
                s.scene_completion_ready && s.scene_completion_status==ISLE_GAME_OK &&
                !s.domain && !s.player && !s.D_8034B674_82ADE4 &&
                !owner.graphics_busy() && !owner.completed_frame() && !owner.pending_setup() &&
                a.phase==ISLE_RAINBOW_ACTOR_DETACHED && a.status==ISLE_GAME_OK && !a.nativeGame && !a.services &&
                !a.D_8034AB94_82A304 && !a.D_8034AB98_82A308 && !a.D_8034AF2C_82A69C &&
                !a.mew_model.object && !a.mew_model.model && !a.mew_model.incarnation &&
                !a.shield_model.object && !a.shield_model.model && !a.shield_model.incarnation &&
                !a.gate_model.object && !a.gate_model.model && !a.gate_model.incarnation && !a.D_8034AF20_82A690.native;
        }
        return;
    }
    if(evidence.saved_input && view.entry &&
        view.entry->operation==ISLE_APPLICATION_ENTRY_TITLE &&
        view.entry->serial==evidence.initial_title_serial) {
        ++evidence.initial_title_retirements;evidence.initial_title_result=view.source_result;
        return;
    }
    if(evidence.saved_input && view.entry &&
        view.entry->operation==ISLE_APPLICATION_ENTRY_OAKS_LAB &&
        view.entry->serial==evidence.initial_oak_serial) {
        ++evidence.initial_oak_retirements;evidence.initial_oak_result=view.source_result;
        return;
    }
    if (evidence.mode==Mode::native_course && evidence.course_probe && view.entry &&
        native_course_operation(view.entry->operation)) {
        try {
            require(!evidence.volcano_music_only,"Volcano retired naturally before the focused music cancellation");
            if(evidence.capture_goal==isle::private_course::CaptureGoal::apple_evolution) {
                require(evidence.apple_profile,"native2-apple retirement lost its canonical profile owner");
                observe_apple_gear(evidence,*evidence.apple_profile,1);
            }
            evidence.course_probe->retired(view);
        }
        catch (const std::exception& error) {
            if (!evidence.menu_failure[0])
                std::snprintf(evidence.menu_failure.data(),evidence.menu_failure.size(),"%s",error.what());
        } catch (...) {
            if (!evidence.menu_failure[0])
                std::snprintf(evidence.menu_failure.data(),evidence.menu_failure.size(),"unknown borrowed course retirement failure");
        }
        return;
    }
    if (menu_mode(evidence.mode) && view.post && evidence.menu_probe) {
        try {
            evidence.menu_probe->retired(*view.post,view.source_result);
            evidence.menu_qualified=evidence.menu_probe->qualified_mask();
        } catch (const std::exception& error) {
            if (!evidence.menu_failure[0])
                std::snprintf(evidence.menu_failure.data(),evidence.menu_failure.size(),"%s",error.what());
        } catch (...) {
            if (!evidence.menu_failure[0])
                std::snprintf(evidence.menu_failure.data(),evidence.menu_failure.size(),"unknown borrowed menu retirement failure");
        }
        return;
    }
    if (post_course_mode(evidence) && view.post && (view.post->camera_source() || view.post->photo_source())) {
        const auto index=view.post->camera_source()?0u:1u;
        auto& p=evidence.post;
        ++p.retirements[index];
        p.joined[index]=joined_post_scene(view,p.serial[index],index==0?9u:15u);
        p.results[index]=view.source_result;
        return;
    }
    if (continuous_campaign(evidence) && view.entry &&
        view.entry->operation==ISLE_APPLICATION_ENTRY_OAKS_LAB &&
        view.entry->serial==evidence.post.oak_serial) {
        auto& p=evidence.post;
        ++p.oak_retirements;
        p.oak_joined=p.oak_exit_observed && p.oak_result==view.source_result;
        return;
    }
    if(post_course_mode(evidence) && view.post && view.post->credits_source()) {
        auto& p=evidence.post;
        const auto* credits=view.post->credits_source();
        p.credits_result=view.source_result;
        p.credits_joined=joined_post_scene(view,p.credits_serial,p.credits_argument) && view.source_result==8 &&
            credits->entry_complete && credits->source_result==8 && !credits->worker &&
            !credits->worker_active && !credits->destination_count;
        return;
    }
    if(continuous_campaign(evidence) && view.entry &&
        view.entry->operation==ISLE_APPLICATION_ENTRY_TITLE &&
        view.entry->serial==evidence.post.title_serial) {
        ++evidence.post.title_retirements;evidence.post.title_result=view.source_result;
        return;
    }
    if (evidence.mode!=Mode::course || !view.beach) return;
    auto& c=evidence.course;
    ++c.retirement_callbacks;
    const auto& source=view.beach->source();
    const auto result=view.beach->result();
    c.retired_entry_serial=view.entry?view.entry->serial:0;
    c.retired_input_scene=source.input_scene;
    c.retired_output_scene=source.output_scene;
    c.retired_result=view.source_result;
    c.retired_end_reason=source.D_beach_802CC018;
    c.retired_player_detached=source.player==nullptr;
    c.retired_music_detached=source.music==nullptr;
    c.retired_graphics_closed=!view.beach->graphics_busy() && !view.beach->completed_frame() && !view.beach->pending_setup();
    c.retired_source_domain_closed=source.domain==nullptr && source.D_beach_802CC0E4==nullptr;
    c.retired_ending_closed=view.beach->ending_source()==nullptr;
    c.post_scene_verified=view.entry && view.entry->operation==ISLE_APPLICATION_ENTRY_BEACH && view.entry->argument==0 &&
        view.beach->status()==isle::beach::LifecycleStatus::retired && view.beach->error()==ISLE_GAME_OK &&
        source.status==ISLE_GAME_OK && source.completed && !source.running && source.scene_requested &&
        source.scene_completion_ready && source.scene_completion_status==ISLE_GAME_OK &&
        c.retired_player_detached && c.retired_music_detached && c.retired_graphics_closed &&
        c.retired_source_domain_closed && c.retired_ending_closed &&
        result && *result==view.source_result && source.output_scene==view.source_result;
}
void write_course_contract(const std::filesystem::path& root) {
    std::ofstream out(root/"proof"/"course-contract.txt");
    out << "invocation=PRIVATE_ROM NEW_OWNED_ROOT course\n"
        << "default_and_explicit_ingress=PRIVATE_ROM NEW_OWNED_ROOT [ingress]\n"
        << "exit0=qualified_Beach_Camera9_Photo15_returned_Oak_Save_Original_Title8_cold_profile_and_real_teardown\n"
        << "exit1=any_failure_including_missing_Source_UI_report_or_join_evidence\n"
        << "next_owner=actual_Camera9_Photo15_Oak13_Save_Original_Title8_no_entry_override\n"
        << "full_application=bounded_first_Beach_post_course_save_continuation_NOT_campaign_or_hardware_parity\n"
        << "source_authority=ethteck/pokemonsnap@df8815e75f3d79618466e01e0827c6165b93d11c\n"
        << "gameplay=original_Runtime_Controller_Input_Audio_GTL_GPU_Photo_only\n"
        << "driving=readonly_original_Source_observations_to_owned_buttons_and_sticks_only\n"
        << "frame_hold=real_ingress_hold_released_without_cancelling_course\n"
        << "phase_indices=0_intro_1_tutorial_2_travel_3_outro_4_retirement\n"
        << "tutorial_evidence=actual_roll_qualifying3_native_input_release_original_followup_message_clear_actual_stick6_then_real_scene_process_join\n"
        << "IsTutorialEnabled=original_course_initialization_choice_NOT_a_tutorial_completion_marker\n"
        << "camera_driver=actual_mark_filtered_F0_positive_then0_outer_grid_B_until_E4_reset_minus1_refreshed_menu_slot22_actual_confirmation_A\n"
        << "post_input=owned_pulses_separated_by_observed_released_published_samples_Photo_A_ONLY_skip0\n"
        << "post_stage_indices=0_choose_1_locate_canonical_photo_2_marked_presentation_3_filter_unwind_4_outer_grid_5_menu_refresh_6_select_Oak22_7_await_confirmation_8_confirm_A_9_Photo_intro_10_assessment_hold_11_assess_A_12_summary_hold_13_Photo_finish_A_14_Oak13_admitted\n"
        << "post_pulse_indices=0_ready_1_await_actual_pressed_publication_2_await_actual_neutral_publication\n"
        << "post_identity=actual_owner_roll_pointer_slot_exact_canonical_nonflag_bytes_to_selected_scored_record_and_Report_species_score_flags_may_revise_record\n"
        << "photo_assessment=actual_selected_capture_bitmap_substantially_visible_then_completed_LUS_presentation_Source_summary_and_acknowledgements_NOT_internal_phase\n"
        << "photo_report=actual_Source_identity_and_new_216x72_summary_then_save_ack2197_real_A_consumed_released_final_values_guidance_ack2302_completed\n"
        << "post_frame_captures=exact_borrowed_canonical_RGBA_later_frames_after_Camera1039_Photo2302_actual_Host_presentation_required_NOT_window_screenshots_external_window_visual_inspection_required\n"
        << "photo_assessment_screenshot=one_actual_selected_capture_NOT_per_item_or_completed_evaluation\n"
        << "post_input_diagnostics=published_Service_samples_and_readonly_actual_Photo_and_Camera_consumed_caches_NO_accessor_calls\n"
        << "outro_evidence=actual_ending_Source_cart_publication_native_animation_terminal0_to1_then_original_scene_return\n"
        << "post_scene_evidence=synchronous_borrow_after_native_Photo_GPU_scene_and_continuation_retirement_before_Manager_acknowledgement\n"
        << "predeclared_artifacts=application-runtime-report.txt,course-contract.txt,course-source.tsv,course-retirement.txt,course-next-entry.txt,post-course-source.tsv,course-photo-batch.tsv\n"
        << "post_ledger_bound=20000_rows_including_header_512_bytes_per_row_maximum\n"
        << "post_capture_bound=4_PPM_files_each_230415_bytes_320x240_RGB_plus_header\n";
    for (const auto* name:captures) out << "original_ingress_capture=" << name << '\n';
    for (const auto* name:course_captures) out << "course_capture=" << name << '\n';
    for (const auto* name:post_captures) out << "post_course_capture=" << name << '\n';
    require(bool(out),"private course artifact/expected-boundary contract could not be predeclared");
}
void write_report(const std::filesystem::path& root,const Evidence& e,const std::string& failure) {
    std::ofstream out(root/"proof"/"application-runtime-report.txt");
    out << "actual_application_runtime=" << (!failure.empty()?"FAILED":"passed") << '\n'
        << "input=explicit_owned_software_NOT_Host_LUS_or_physical\n"
        << "audio=actual_native_RSP_checked_SDL_dummy_NOT_hardware_playback\n"
        << "graphics=actual_CPU_Vulkan_canonical_RGBA_copied_LUS_OpenGL\n"
        << "capture_scope=borrowed_canonical_RDP_RGBA_NOT_window_external_window_required_for_UI_visual_proof\n"
        << "scene_selection=original_Manager_results_only\n"
        << "hardware_numerical_pixel_parity_full_game_Windows_runtime=not_claimed\n";
    if (!failure.empty()) out << "failure=" << failure << '\n';
    if(e.mode==Mode::beach_magikarp_local_copy) {
        const auto& m=e.magikarp_copy;
        out<<"private_regression=beach-magikarp-local-copy\n"
            <<"fixture_scope=direct_native_admission_NOT_gameplay_NOT_qualification_NOT_opaque_case_diagnosis\n"
            <<"fixture_trigger=actual_Player_model_root_after_actual_factory\n"
            <<"descriptor=automatic_value_copy_of_actual_Source_magikarp\n"
            <<"written_spawn_fields=id129_translation0_euler0_scale1_ONLY\n"
            <<"malformed_tuple_cases=not_run_sticky_native_failures_not_cleared\n"
            <<"local_copy_attempted="<<m.attempted<<" distinct_automatic_descriptor="<<m.local_definition
            <<" Source_call_fence_result="<<int(m.fence)<<" native_context_result="<<int(m.context)
            <<" native_current_block_result="<<int(m.current_block)<<" native_add_one_result="<<int(m.add_one)<<'\n'
            <<"native_model_result="<<int(m.model)<<" factory_position_result="<<int(m.factory_position)
            <<" trigger_model_result="<<int(m.trigger_model)<<" trigger_root_result="<<int(m.trigger_position)
            <<" postcopy_x_result="<<int(m.postcopy[0])<<" postcopy_y_result="<<int(m.postcopy[1])
            <<" postcopy_z_result="<<int(m.postcopy[2])<<" canonical_position_result="<<int(m.position)<<'\n'
            <<"actual_Actor129_model_Owner_membership_current_block_transforms_proven="<<m.proven
            <<" current_block_index="<<m.block_index<<'\n'
            <<"factory_position="<<m.initial_position.x<<','<<m.initial_position.y<<','<<m.initial_position.z
            <<" trigger_root="<<m.trigger_root.x<<','<<m.trigger_root.y<<','<<m.trigger_root.z
            <<" postcopy_position="<<m.final_position.x<<','<<m.final_position.y<<','<<m.final_position.z<<'\n'
            <<"canonical_rotation="<<m.placement.rotation.x<<','<<m.placement.rotation.y<<','<<m.placement.rotation.z
            <<" canonical_initialization_scale="<<m.placement.scale.x<<','<<m.placement.scale.y<<','<<m.placement.scale.z<<'\n';
    }
    if(e.rainbow_retry.requested) {
        const auto& retry=e.rainbow_retry;
        out<<"private_regression=native6-retry-stop\n"
            <<"fixture_scope=authored_access_NOT_natural_Mew_NOT_post_course_or_Save\n"
            <<"pixel_evidence=actual_presentation_readiness_no_images_written\n"
            <<"Rainbow_successful_retirements="<<retry.retirements<<" result="<<retry.result
            <<" first_owner_detached="<<retry.detached
            <<" retained_Photos_fresh_Detector_state="<<retry.fresh_detector
            <<" stopped_owner_held_frame="<<retry.held_frame<<'\n';
        for(const auto& entry:retry.entry)
            out<<"Rainbow_serial="<<entry.serial<<" updates="<<entry.updates
                <<" intro="<<entry.intro<<" controls="<<entry.controls
                <<" gameplay_presentation="<<entry.presented<<'\n';
    }
    if(e.saved_input) {
        e.saved_input->write_evidence(out);
        out<<"private_qualification="<<(e.resume_river?"campaign-resume-river":
                e.resume_volcano?"campaign-resume-volcano":e.resume_one?"campaign-resume-one":"campaign-resume")
            <<"\nprofile_provenance=LOADED_PRESERVED_INPUT"
            <<"\nunseeded_profile=false authored_course_profile=false"
            <<"\nName_evidence=N/A_not_entered no_synthetic_confirmations=true"
            <<"\nscheduling_epoch=NEW_diagnostic_policy_history_NOT_inherited_ride_history"
            <<"\nfresh_campaign_proof=NOT_claimed independent_fresh_run_required"
            <<"\nresume_course_selection="<<(e.resume_explicit_course>=0?"explicit_legal_course":"existing_first_policy_ride")
            <<" explicit_requested_course="<<e.resume_explicit_course<<" actual_requested_course="<<e.requested_course
            <<"\nresume_scope="<<(e.resume_one?"onelegalride_NOT_fresh_NOT_full_campaign":"preserved_input_full_campaign_NOT_fresh")
            <<"\ninitial_Boot_ready_exact_independent_baseline="<<e.boot_loaded_input
            <<"\ninitial_Title_serial="<<e.initial_title_serial<<" retired="<<e.initial_title_retirements
            <<" result="<<e.initial_title_result<<" actual_entry_notices="<<e.initial_title_notices
            <<" observed_Continue11_notice2="<<e.initial_continue
            <<"\ninitial_Oak11_serial="<<e.initial_oak_serial<<" retired="<<e.initial_oak_retirements
            <<" result="<<e.initial_oak_result
            <<"\ninherited_trips_counted_as_new=0 newly_acknowledged_saved_trips="<<e.campaign_trips
            <<" newly_published_Reports="<<e.new_published_reports
            <<" newly_retained_assessments="<<e.new_retained_assessments
            <<"\nnew_capture_scope=only_current_diagnostic_trip_directories_and_course_epochs"
            <<"\ncompletion_requirement="<<(e.resume_one?"one_new_acknowledged_ride_NOT_full_campaign":
                "actual_rewards_six_signs_Mew_and_joined_credits")
            <<"\nsource_final_inventory_and_bytes_unchanged="<<e.source_unchanged<<'\n';
        if(!e.source_failure.empty())out<<"source_nonmutation_failure="<<e.source_failure<<'\n';
        if(e.resume_river)out
            <<"River_profile_origin=EXTERNALLY_SUPPLIED_naturally_earned_Apple_only_provenance_NOT_proven_by_flag\n"
            <<"River_scope=one_actual_River3_ride_NOT_fresh_NOT_full_campaign\n"
            <<"River_capture_goal=ordinary_photographs_strict_actual_frozen_objective_predicate\n"
            <<"River_required_species="<<static_cast<int>(e.river_objective)
            <<"\nRiver_Source_score="<<e.river_source_score<<" captured_digest="<<e.river_capture_digest
            <<" selected="<<bool(e.river_report_stages&1)
            <<" assessed="<<bool(e.river_report_stages&2)
            <<" published="<<bool(e.river_report_stages&4)
            <<" acknowledged_Save="<<bool(e.river_report_stages&8)
            <<" exact_cold="<<(e.river_report_stages==15 && e.post.cold_profile)
            <<"\nRiver_gear_flags012_entry_ack_cold="<<e.river_gear_flags[0]<<','
            <<e.river_gear_flags[1]<<','<<e.river_gear_flags[2]
            <<"\nRiver_inherited_Reports_generation_historicalSaves=baseline_only_NOT_this_ride_proof\n"
            <<"River_Report_wire_identity=PhotoBatch_normalized_roll_slot_full_wire_and_exact_final_cold_snapshot\n";
        if(e.post.committed) {
            const auto& before=e.saved_input->baseline();
            int reports_before=0;std::int64_t score_before=0;
            int reports_after=0;std::int64_t score_after=0;
            for(std::size_t slot=0;slot<isle::save::game_report_count;++slot) {
                const auto old_present=before.photo_present(isle::save::PhotoSet::report,slot);
                const auto new_present=e.post.committed.photo_present(isle::save::PhotoSet::report,slot);
                const auto old_score=before.report_score(slot),new_score=e.post.committed.report_score(slot);
                require(old_present && new_present && old_score && new_score,
                    "loaded campaign final Report delta observations unavailable");
                reports_before+=old_present.value;reports_after+=new_present.value;
                score_before+=old_score.value;score_after+=new_score.value;
            }
            out<<"inherited_generation="<<before.generation()
                <<" final_acknowledged_generation="<<e.post.committed.generation()
                <<" new_generation_delta="<<e.post.committed.generation()-before.generation()
                <<"\ninherited_Reports="<<reports_before<<" inherited_Report_score="<<score_before
                <<" final_Reports="<<reports_after<<" final_Report_score="<<score_after
                <<" new_Report_count_delta="<<reports_after-reports_before
                <<" new_Report_score_delta="<<score_after-score_before<<'\n';
            for(const unsigned flag:{0u,1u,2u,5u}) {
                const auto old_flag=before.player_flag(flag),new_flag=e.post.committed.player_flag(flag);
                require(old_flag && new_flag,"loaded campaign equipment delta observations unavailable");
                out<<"equipment_flag="<<flag<<" inherited="<<old_flag.value<<" final="<<new_flag.value
                    <<" newly_awarded="<<(!old_flag.value && new_flag.value)<<'\n';
            }
        }
    }
    for (std::size_t n=0;n<scene_count;++n)
        out << scene_names[n] << " updates=" << e.updates[n] << " canonical_frames=" << e.frames[n]
            << " actual_LUS_presentations=" << e.presentations[n] << '\n';
    for (std::size_t n=0;n<captures.size();++n)
        out << captures[n] << (e.rainbow_retry.requested ? " presented_readiness=" : " captured=")
            << e.captured[n] << '\n';
    out << "diagnostic_disabled_metadata=" << e.disabled_metadata << " immediate_stop_before_first_pump=" << e.cold_stop
        << " original_entries=" << e.entries << '\n'
        << "input_read_requests=" << e.read_requests << " real_read_completions=" << e.read_completions
        << " pending_read_retrace_skips=" << e.read_skips << " publication_acknowledgements=" << e.publication_acknowledgements << '\n'
        << "coalesced_actual_ticks=" << e.coalesced_ticks << " GTL_dropped_retraces=" << e.dropped_retraces
        << " actual_update_claim_blocked=" << e.blocked_claim << " actual_update_claim_resumed=" << e.resumed_claim << '\n'
        << "withheld_input_actual_retraces=" << e.input_hold_ticks << " accepted_PCM_during_input_hold=" << e.input_hold_audio << '\n'
        << "held_completed_frame=" << e.frame_hold << " held_frame_actual_retraces=" << e.frame_hold_ticks
        << " accepted_PCM_during_frame_hold=" << e.frame_hold_audio << " stop_while_frame_held=" << e.stop_while_held << '\n'
        << "released_actual_frames=" << e.released_frames << " optional_present_declines=" << e.declined_frames
        << " admitted_submissions=" << e.submissions << " retired_terminals=" << e.terminals << '\n'
        << "source_Boot_first_wait=" << e.boot_wait << " source_Boot_completed=" << e.boot_complete
        << " source_new_game_result0_notice1=" << e.menu_result << " source_Name_confirming=" << e.name_confirming
        << " source_Name_confirmed=" << e.name_confirmed
        << (menu_mode(e.mode)?" source_Oak_original_authored_menu_result=":" source_Oak_confirmed_course=") << e.oak_result << '\n'
        << "native_Beach_camera_changes=" << e.beach_camera_changes << " original_main_music=" << e.main_music << '\n'
        << "native_GPU_Photo_Manager_retired=" << e.native_retired << " Input_Service_stopped=" << e.input_stopped
        << " SDL_audio_stream_drained=" << e.audio_drained << " Host_owners_released=" << e.host_released
        << " accepted_dummy_PCM_frames=" << e.accepted_pcm << '\n';
    out << "native_retirement_deadline=" << e.native_retirement_deadline << '\n';
    if (menu_mode(e.mode)) {
        out << "mode=" << (credit_argument(e.mode)?"credits":"menus")
            << " credits_argument=" << credit_argument(e.mode) << '\n'
            << "canonical_photo_scores_comments_profile_flags_and_notices=AUTHORED_API_inputs_NOT_captured_gameplay\n"
            << "actual_Manager_menu_entries=" << e.menu_entries << " actual_menu_updates=" << e.menu_updates
            << " actual_menu_canonical_frames=" << e.menu_frames << " actual_menu_LUS_presentations=" << e.menu_presentations << '\n'
            << "qualified_menu_mask=" << e.menu_qualified << " requested_Root_reachable_mask=" << menu_target(e.mode) << '\n'
            << "Root_reachability_End24_Gallery23_Credits20=NOT_claimed_no_discovered_Original_producer\n";
        if (e.menu_failure[0]) out << "actual_borrowed_menu_failure=" << e.menu_failure.data() << '\n';
    }
    if (e.mode==Mode::native_course && !e.rainbow_retry.requested) {
        out<<"mode=native_course requested_course="<<e.requested_course
            <<(e.saved_input?"\ncanonical_unlocked_profile=LOADED_PRESERVED_INPUT_NOT_fresh_NOT_authored":
                (e.campaign_first_unlock || e.full_campaign || e.campaign_retained)?
                "\ncanonical_unlocked_profile=UNSEEDED_actual_Name_NO_authored_progress":
                "\ncanonical_unlocked_profile=AUTHORED_API_input_NOT_natural_progression")
            <<((e.empty_course || e.post.natural_empty)?"\nactual_Source_natural_empty_course_result13_and_Manager_Oak13=":
                "\nactual_Source_natural_course_result9_and_Manager_CameraCheck9=")<<e.course_api_completed
            <<"\nactual_course_updates="<<e.course_updates<<" canonical_course_frames="<<e.course_frames
            <<" unseeded_initial_profile_verified="<<e.unseeded_profile
            <<" actual_saved_known="<<e.natural_known<<" actual_saved_unlocked="<<e.natural_unlocked
            <<" input_only_course_objective="<<static_cast<int>(e.capture_goal)
            <<" actual_course_LUS_presentations="<<e.course_presentations<<'\n';
        if(e.volcano_music_only)
            out<<"private_qualification=native2-music\n"
                <<"Volcano_armed_without_song_registered6_Player_restored6="<<(e.volcano_restored_update!=0)
                <<" restored_update="<<e.volcano_restored_update
                <<" request_audio_epoch="<<e.volcano_request_epoch
                <<" later_synthesis_epoch="<<e.volcano_synthesis_epoch
                <<" accepted_frames_after_synthesis="<<e.volcano_pcm_after_synthesis
                <<" normal_cancellation_requested="<<e.volcano_music_cancel
                <<"\nGame_Audio_RSP_retired="<<e.audio_retired
                <<"\nnatural_course_post_course_Save_completion=NOT_claimed\n";
        if(e.capture_goal==isle::private_course::CaptureGoal::lapras_photographs)
            out<<"private_qualification=campaign-lapras\n"
                <<"Lapras_origin=UNSEEDED_actual_Name_NO_authored_progress_or_gear\n"
                <<"Lapras_entry_gear_flags012="<<e.lapras_entry_gear<<" later_natural_rewards=permitted_never_cleared\n"
                <<"Lapras_late_Report_Camera_Source_score="<<e.lapras_source_score
                <<" exact_selected="<<bool(e.lapras_report_stages&1)
                <<" exact_assessed="<<bool(e.lapras_report_stages&2)
                <<" exact_published="<<bool(e.lapras_report_stages&4)
                <<" exact_acknowledged_Save="<<bool(e.lapras_report_stages&8)
                <<" exact_cold_Report="<<(bool(e.lapras_report_stages&8) && e.post.cold_profile)<<'\n'
                <<"Lapras_Report_identity_requirement=actual_late_capture_existing_PhotoBatch_owner_roll_slot_normalized_full_wire_identity\n";
        if(e.capture_goal==isle::private_course::CaptureGoal::apple_evolution) {
            out<<"private_qualification=native2-apple\n"
                <<"authored_course2_access_and_Apple_only=AUTHORED_API_initialization_NOT_natural_progression\n"
                <<"Apple_evolution_requirements=actual163_consume_new_identity_hit_controller_dive_appearance_qualified_raw5_6_and_Camera_Source_positive5_6_exact_Reports\n";
            for(std::size_t boundary=0;boundary<e.apple_gear_flags.size();++boundary) {
                const auto flags=e.apple_gear_flags[boundary];
                out<<"canonical_gear_boundary="<<apple_gear_boundaries[boundary]<<" observed="<<(flags>=0)
                    <<" Apple_flag0="<<(flags<0?-1:int(bool(flags&1)))
                    <<" Pester_flag1="<<(flags<0?-1:int(bool(flags&2)))
                    <<" Flute_flag2="<<(flags<0?-1:int(bool(flags&4)))<<'\n';
            }
            for(std::size_t i=0;i<e.apple_source_scores.size();++i) {
                const auto stages=e.apple_report_stages[i];
                out<<"Apple_evolution_Report_species="<<i+5<<" Camera_Source_score="<<e.apple_source_scores[i]
                    <<" exact_selected="<<bool(stages&1)<<" exact_assessed="<<bool(stages&2)
                    <<" exact_published_canonical_Report="<<bool(stages&4)
                    <<" exact_acknowledged_Save_Report="<<bool(stages&8)
                    <<" exact_cold_reopened_Report="<<(bool(stages&8) && e.post.cold_profile)<<'\n';
            }
            out<<"Apple_evolution_Report_identity=existing_PhotoBatch_owner_roll_slot_normalized_full_wire_identity_NOT_raw_primary_ID_only\n";
        }
        if(e.native_fail_live)
            out<<"private_qualification=consumer_failure_while_live_Rainbow_frame_held_NOT_sticky_native_fault\n"
                <<"expected_consumer_failure_triggered="<<e.native_failure_triggered
                <<" live_entry="<<e.native_failure_entry
                <<" final_Runtime_error="<<static_cast<int>(e.close_runtime_error)
                <<" final_clock_failed="<<e.close_clock_failed<<'\n';
        out<<"one_profile_campaign="<<e.full_campaign<<" actual_saved_trips="<<e.campaign_trips
            <<" complete_rewards_signs_Mew="<<e.campaign_complete
            <<" aggregate_course_updates="<<e.campaign_updates<<" aggregate_course_frames="<<e.campaign_frames
            <<" aggregate_course_presentations="<<e.campaign_presentations<<'\n';
        if(e.campaign_empty)
            out<<"private_qualification=native3-empty-campaign authored_access_and_gear_physical_empty_flow_isolation\n"
                <<"progression_scope=NOT_unseeded_NOT_natural_reward_NOT_full_campaign\n"
                <<"ordinary_photograph_goal_optional_empty_permission=true owned_course_input_policy=NO_A actual_A_requests_suppressed="<<e.empty_suppressed_a
                <<" exact_unchanged_Report_Save="<<e.empty_save_verified
                <<" empty_qualification="<<(e.empty_qualified?"passed":"FAILED")<<'\n';
        if(e.campaign_retained)
            out<<"private_qualification=campaign-retained bounded_Beach_trips=2 NOT_full_campaign\n"
                <<"retained_qualification="<<(e.retained_qualified?"passed":"FAILED")
                <<" first_acknowledged_generation="<<e.retained_first_generation
                <<" first_saved_Reports="<<e.retained_first_reports<<" first_saved_score="<<e.retained_first_score
                <<" second_saved_exact_prior_Reports="<<e.retained_save_verified
                <<" actual_default_OLD_Source_consumed_A="<<e.post.retained_old_confirmed_a<<'\n';
        if(e.menu_failure[0])out<<"actual_borrowed_course_failure="<<e.menu_failure.data()<<'\n';
    }
    if (e.mode==Mode::course) {
        const auto& c=e.course;
        out << "mode=course\n"
            << "qualification=" << (c.qualified && failure.empty()?"completed_Beach_Camera9_Photo15_Oak_Save_Title8_cold_profile":"FAILED") << '\n'
            << "full_application=bounded_first_course_save_continuation_NOT_natural_campaign\n"
            << "course_exit_contract=0_only_for_complete_original_course_post_course_and_teardown_other_failures_1\n"
            << "source_rows=" << c.source_rows << " shutter_button_presses=" << c.shutter_presses
            << " source_roll_photos=" << c.photos << " source_qualifying_photos=" << c.qualifying_photos
            << " native_movement_changes=" << c.movement_changes << " actual_stick_updates=" << c.stick_updates << '\n'
            << "source_intro_seen=" << c.intro_seen << " source_intro_finished=" << c.intro_finished
            << " source_tutorial_seen=" << c.tutorial_seen << " source_tutorial_input_released=" << c.tutorial_input_released
            << " source_tutorial_followup_message=" << c.tutorial_followup_seen
            << " source_tutorial_followup_message_cleared=" << c.tutorial_followup_cleared
            << " source_tutorial_stick_after_message=" << c.tutorial_stick_after_message << " source_outro_seen=" << c.outro_seen
            << " source_retiring_seen=" << c.retiring_seen << " original_post_scene_verified=" << c.post_scene_verified << '\n'
            << "original_ending_sound_observed=" << c.ending_sound_seen
            << " original_outro_cart_wait_observed=" << c.ending_cart_wait_seen
            << " original_outro_animation_terminal_observed=" << c.ending_cart_terminal_seen << '\n'
            << "actual_next_entry_serial=" << c.next_serial << " actual_next_entry_operation=" << int(c.next_operation)
            << " actual_next_entry_argument=" << c.next_argument
            << " post_course_return=" << e.post.returned << '\n'
            << "course_frame_hold_released_without_stop=" << (e.frame_hold && !e.stop_while_held) << '\n';
        for (std::size_t n=0;n<c.phases.size();++n) out << "course_source_phase_" << n << "_observations=" << c.phases[n] << '\n';
        for (std::size_t n=0;n<course_captures.size();++n) out << course_captures[n] << " captured=" << c.captured[n] << '\n';
    }
    if (e.mode==Mode::course) {
        const auto& c=e.course;
        std::ofstream retired(root/"proof"/"course-retirement.txt");
        retired << "actual_completed_Beach_observer_calls=" << c.retirement_callbacks
            << " retired_entry_serial=" << c.retired_entry_serial << '\n'
            << "original_input_scene=" << c.retired_input_scene << " original_output_scene=" << c.retired_output_scene
            << " actual_original_result=" << c.retired_result << " original_end_reason=" << c.retired_end_reason << '\n'
            << "actual_Player_detached=" << c.retired_player_detached << " actual_Music_detached=" << c.retired_music_detached
            << " actual_GPU_Photo_frame_closed=" << c.retired_graphics_closed
            << " actual_original_source_domain_closed=" << c.retired_source_domain_closed
            << " actual_ending_owner_closed=" << c.retired_ending_closed
            << " original_post_scene_verified=" << c.post_scene_verified << '\n'
            << "Runtime_native_Manager_retired=" << e.native_retired << " Input_stopped=" << e.input_stopped
            << " Audio_drained=" << e.audio_drained << " Host_released=" << e.host_released << '\n';
        std::ofstream next(root/"proof"/"course-next-entry.txt");
        next << "actual_original_Manager_next_serial=" << c.next_serial << '\n'
            << "actual_typed_operation=" << int(c.next_operation) << " actual_argument=" << c.next_argument << '\n'
            << "actual_typed_owner=" << (c.next_operation==ISLE_APPLICATION_ENTRY_CAMERA_CHECK?"CameraCheck":
                c.next_operation==ISLE_APPLICATION_ENTRY_PHOTO_CHECK?"PhotoCheck":"unexpected") << '\n'
            << "qualified_completed_course_post_course=" << (c.qualified && failure.empty()) << '\n'
            << "full_application=bounded_first_course_save_continuation_NOT_natural_campaign\n";
        require(bool(retired) && bool(next),"private actual retirement/next-entry artifacts could not be retained");
    }
    if (post_course_mode(e)) {
        const auto& p=e.post;
        out<<"requested_returned_Oak_cancel="<<e.returned_oak_cancel<<" actual_Oak_save_acknowledged="<<p.oak_saved
            <<" generation_before="<<p.save_generation_before<<" acknowledged_generation="<<p.save_generation
            <<" Source_Oak_result="<<p.oak_result<<" Source_Oak_exit_observed="<<p.oak_exit_observed<<'\n'
            <<"actual_Credits18_serial="<<p.credits_serial<<" updates="<<p.credits_updates<<" frames="<<p.credits_frames
            <<" LUS_presentations="<<p.credits_presentations<<" visible_presented="<<p.credits_visible
            <<" Original_result="<<p.credits_result<<" joined="<<p.credits_joined<<'\n'
            <<"actual_Source_Title8_serial="<<p.title_serial<<" updates="<<p.title_updates<<" frames="<<p.title_frames
            <<" LUS_presentations="<<p.title_presentations<<" visible_presented="<<p.title_presented
            <<" Source_UI_state="<<p.title_state<<" cold_reopened_exact_canonical_profile="<<p.cold_profile<<'\n';
        out<<"course_return_kind="<<(p.natural_empty?"direct_natural_empty_course13":
                p.serial[1]?"nonempty_Photo_assessment13":
                p.returned && p.serial[0]?"nonempty_Camera_no_better_Report13":"no_completed_return_observed")
            <<" exact_empty_Save_Reports_unchanged="<<p.empty_reports_unchanged<<'\n';
        out<<"actual_captured_batch="<<p.batch_count<<" marked="<<p.batch_marked
            <<" selected_scored="<<p.batch_selected<<" exact_Source_Reports="<<p.batch_reported
            <<" assessed="<<p.batch_assessed<<" retained="<<p.batch_retained
            <<" default_OLD_Source_consumed_A="<<p.retained_old_confirmed_a
            <<" assessment_scope=one_actual_selected_batch_image_NOT_per_item_screenshot\n";
        out << "post_source_rows=" << p.rows << " source_marked=" << p.marked << " source_scored=" << p.scored
            << " assessment_mask=" << p.assessment_mask << " ordered_assessment_progress=" << p.assessment_progress
            << " report_before=" << p.report_before << " report_after=" << p.report_after
            << " score_before=" << p.score_before << " score_after=" << p.score_after
            << " actual_return_Oak13_serial=" << p.oak_serial << " return_Oak_presented=" << p.oak_presented
            << " return_Oak_updates=" << p.oak_updates << " return_Oak_frames=" << p.oak_frames
            << " return_Oak_LUS_presentations=" << p.oak_presentations << '\n'
            << "camera_filter_seen=" << p.filter_seen << " camera_filter_unwound=" << p.filter_unwound
            << " camera_menu_reset=" << p.menu_reset << " camera_menu_refreshed=" << p.menu_refreshed
            << " camera_actual_confirmation=" << p.confirmation_seen << '\n'
            << "marked_roll=" << p.marked_roll << " marked_species=" << p.marked_species
            << " marked_revision=" << p.marked_revision << " marked_digest=" << p.marked_digest
            << " selected_roll=" << p.selected_roll << " selected_species=" << p.selected_species
            << " selected_revision=" << p.selected_revision << " selected_score=" << p.selected_score
            << " selected_digest=" << p.selected_digest << " selected_identity=" << p.selected_identity
            << " report_slot=" << p.report_slot << " report_digest=" << p.report_digest
            << " report_identity=" << p.report_identity << '\n'
            << "summary_element_serial=" << p.summary_serial << " initial_element_serial=" << p.initial_element_serial
            << " summary_width=" << p.summary_width << " summary_height=" << p.summary_height
            << " summary_seen=" << p.summary_seen << " last_summary_visible=" << p.summary_visible
            << " screenshot_visual_inspection=external_window_required_canonical_PPM_is_NOT_window summary_text_completion_at_final_ack2302=" << bool(p.final_ack_serial) << '\n';
        out << "camera_intro_prompt=" << p.intro_prompt_seen << " presented=" << p.intro_presented
            << " actual_A_requested=" << p.intro_ack_requested << " Source_A_consumed=" << p.intro_ack_consumed
            << " retired_Photo_element_observed_without_fault=" << p.retired_element_seen << '\n';
        out << "photo_save_ack_serial=" << p.save_ack_serial << " actual_A_requested=" << p.save_ack_requested
            << " Source_A_consumed=" << p.save_ack_consumed << " actual_release_observed=" << p.save_ack_released
            << " final_ack_serial=" << p.final_ack_serial << " camera_final_intro_ack_serial=" << p.intro_ack_serial << '\n'
            << "photo_assessment_capture=selected_capture_bitmap_NOT_per_item_or_completed_evaluation\n";
        for (std::size_t i=0;i<post_captures.size();++i)
            out << post_captures[i] << " ready_Source_update=" << p.ready_update[i]
                << " ready_retrace=" << p.ready_retrace[i] << " excluded_frame_ordinal=" << p.frame_floor[i]
                << " captured_canonical_frame_ordinal=" << p.capture_frame[i]
                << " completed_Host_presentation=" << p.capture_presentation[i]
                << " ready_ack_serial=" << p.ready_ack_serial[i] << " ready_pinned_ack_line=" << p.ready_ack_line[i]
                << " actual_helper_polls=" << p.ready_ack_polls[i] << '\n';
        for (std::size_t i=0;i<2;++i)
            out << (i==0?"CameraCheck9":"PhotoCheck15") << " serial=" << p.serial[i]
                << " updates=" << p.updates[i] << " frames=" << p.frames[i] << " presentations=" << p.presentations[i]
                << " retirements=" << p.retirements[i] << " original_result=" << p.results[i]
                << " actual_native_GPU_Source_join=" << p.joined[i] << '\n';
        for (std::size_t i=0;i<post_captures.size();++i)
            out << post_captures[i] << " captured=" << p.captured[i] << '\n';
    }
    require(bool(out),"private Runtime report could not be retained");
}
bool varied(std::span<const std::byte> rgba,int left,int top,int right,int bottom) {
    const auto first=static_cast<std::size_t>(top*320+left)*4;
    for (int y=top;y<bottom;++y) for (int x=left;x<right;++x) {
        const auto at=static_cast<std::size_t>(y*320+x)*4;
        if (!std::equal(rgba.begin()+first,rgba.begin()+first+3,rgba.begin()+at)) return true;
    }
    return false;
}
std::uint64_t digest(std::span<const std::byte> bytes) noexcept {
    std::uint64_t hash=14695981039346656037ull;
    for (const auto value:bytes) { hash^=std::to_integer<unsigned char>(value);hash*=1099511628211ull; }
    return hash;
}
using Tick = h::ProgressTick;
struct Timeline {
    g::Host& host;
    isle::game_audio::Driver& audio;
    h::Progress progress;
    app::Runtime* runtime=nullptr;
    void* display_owner=nullptr;
    IsleGameResult (*display_service)(void*) noexcept=nullptr;
    Timeline(g::Host& actual,in::Service& input,isle::game_audio::Driver& driver,SoftwareController& controller)
        : host(actual),audio(driver),progress(h::direct_platform(actual),input,driver,{&controller,[](void* owner) noexcept {
            g::Input acquired;
            acquired.ports=static_cast<SoftwareController*>(owner)->sample();
            acquired.completed=true;
            return acquired;
        }}) {}
    void bind(h::GtlClock& clock,app::Runtime& application) {
        progress.bind(clock,{&application,[](void* owner,const in::EventResult& completed) noexcept {
            return static_cast<app::Runtime*>(owner)->acknowledge_input(completed)==ISLE_GAME_OK;
        }});
        runtime=&application;
        require(application.bind_post_course_progress(progress,{this,[](void* owner) noexcept {
            auto& timeline=*static_cast<Timeline*>(owner);
            if (timeline.display_service) return timeline.display_service(timeline.display_owner);
            if (timeline.runtime->completed_frame()) return timeline.runtime->release_completed();
            return ISLE_GAME_OK;
        }})==ISLE_GAME_OK,application.message());
    }
    Tick advance(bool strict) {
        const auto tick=progress.poll();
        if (strict) require(progress.status()==h::ProgressStatus::running,
            progress.message()[0]?progress.message():"actual host quit before scenario completion");
        return tick;
    }
    static std::uint32_t raw(const Tick& tick) noexcept { return h::Progress::raw(tick); }
};
void remember_failure(std::string& failure,const char* message) {
    if (failure.empty()) {
        failure=message && message[0]?message:"unspecified actual Runtime consumer failure";
        std::cerr<<"first actual Runtime consumer failure: "<<failure<<'\n';
    }
}
// Every ordinary assertion is caught BEFORE the Runtime unique_ptr unwinds.
// Retire the actual native/GPU/Photo owners even after a sticky Source failure.
// A deadline is failure, NEVER a GPU/native terminal or a fabricated completion.
void close_application(std::unique_ptr<app::Runtime>& application,h::GtlClock& clock,
        in::Service& input,SoftwareController& controller,Timeline& timeline,
        const std::filesystem::path& root,Evidence& evidence,std::string& failure) {
    evidence.native_retired=false; // A prior cold-stop scope cannot certify this Runtime.
    evidence.close_runtime_error=ISLE_GAME_OK;
    evidence.close_clock_failed=false;
    if (!application) return;
    application->request_stop();
    controller.buttons=0;
    controller.stick_x=controller.stick_y=0;
    timeline.progress.set_policy({false,false,false,false,true});
    timeline.progress.set_deadline(Time::now()+std::chrono::seconds(90),
        "actual Runtime shutdown deadline: native/GPU/Photo owners remain live");
    while (!application->stopped()) {
        if (timeline.progress.deadline_expired()) {
            evidence.native_retirement_deadline=true;
            remember_failure(failure,"actual Runtime shutdown deadline: native/GPU/Photo owners remain live");
            evidence.submissions+=clock.stats().submissions;
            evidence.terminals+=clock.stats().terminals;
            evidence.dropped_retraces+=clock.stats().dropped_retraces;
            std::cerr << "actual Runtime shutdown deadline: native/GPU/Photo owners remain live; first failure: "
                      << failure << "; Runtime: " << application->message() << '\n';
            if(evidence.saved_input) {
                try {evidence.saved_input->verify_source_unchanged();evidence.source_unchanged=true;}
                catch(const std::exception& error) {
                    evidence.source_failure=error.what();remember_failure(failure,error.what());
                }
            }
            try { write_report(root,evidence,failure); } catch (...) {}
            // There is no legal Runtime destructor before stopped(). A broken
            // retirement must fail visibly, not terminate during unwinding or
            // destroy borrowed Audio/SDL underneath a live native/GPU owner.
            std::cerr.flush();std::cout.flush();std::_Exit(EXIT_FAILURE);
        }
        const auto tick=timeline.advance(false);
        if (input.pending_read()) {
            const auto completed=timeline.progress.complete_input();
            if (!completed.completed || !completed.completion_accepted)
                remember_failure(failure,"real input completion failed during Runtime cancellation");
            else ++evidence.read_completions;
        }
        (void)application->pump(Timeline::raw(tick));
        if (application->completed_frame()) {
            if (application->release_completed()!=ISLE_GAME_OK)
                remember_failure(failure,"actual completed frame release failed during Runtime cancellation");
            else ++evidence.released_frames;
        }
        (void)timeline.progress.idle();
    }
    if (application->error()!=ISLE_GAME_OK) remember_failure(failure,application->message());
    evidence.close_runtime_error=application->error();
    evidence.close_clock_failed=clock.failed();
    const auto view=application->view();
    const bool native_retired=!application->scene_active() && !application->completed_frame() &&
        !view.entry && !view.startup && !view.name && !view.oak && !view.beach && !view.post && !view.rainbow &&
        !view.tunnel && !view.volcano && !view.river && !view.cave && !view.valley &&
        clock.stopped() && clock.stats().submissions==clock.stats().terminals;
    evidence.native_retired=native_retired;
    if (!native_retired)
        remember_failure(failure,"stopped Runtime retained a scene, Photo/frame, Manager entry or actual GTL terminal");
    if (clock.failed()) remember_failure(failure,"actual GTL fault remains after stopped Runtime retirement");
    evidence.submissions+=clock.stats().submissions;
    evidence.terminals+=clock.stats().terminals;
    evidence.dropped_retraces+=clock.stats().dropped_retraces;
    timeline.progress.unbind();
    timeline.progress.clear_deadline();
    application.reset(); // Only after actual stopped()/native/graphics retirement.
}
void exercise_cold_stop(const isle::rom::Snapshot& snapshot,const isle::menu::Catalog& catalog,
        isle::game::State& state,in::Service& input,SoftwareController& controller,
        Timeline& timeline,const std::filesystem::path& root,Evidence& evidence) {
    h::GtlClock clock({1,1,2,true,0});
    std::unique_ptr<app::Runtime> application;
    std::string failure;
    try {
        auto made=app::Runtime::create(snapshot,catalog,state,input,timeline.audio.session(),clock,{true});
        require(bool(made),made.message.data());
        application=std::move(made.runtime);
        timeline.bind(clock,*application);
        timeline.progress.set_policy({false,false,false,false,true});
        // create() has already consumed the clock's one-shot stopped action.
        // Stop must consult actual stopped state, not wait for a second action.
        require(clock.stopped() && !application->scene_active() && !application->view().entry,
            "cold Runtime created an unsolicited scene");
        application->request_stop();
        require(application->pump(Timeline::raw(timeline.advance(true))),application->message());
        require(application->stopped() && !state.initialization_attempted() && !state.initialized() &&
            !application->scene_active() && !application->completed_frame() && !application->view().entry &&
            clock.stats().updates==0 && clock.stats().submissions==0 && clock.stats().terminals==0,
            "immediate stop before first pump lost the one-shot stopped action or entered Boot");
        require(application->pump(Timeline::raw(timeline.advance(true))) && application->stopped(),
            "closed Runtime pump reopened the original Manager");
        evidence.cold_stop=true;
    } catch (const std::exception& error) { remember_failure(failure,error.what()); }
      catch (...) { remember_failure(failure,"unknown immediate-stop consumer failure"); }
    close_application(application,clock,input,controller,timeline,root,evidence,failure);
    if (!failure.empty()) throw std::runtime_error(failure);
}
class Scenario {
public:
    Scenario(app::Runtime& runtime,h::GtlClock& clock,in::Service& input,SoftwareController& controller,
            isle::game::State& state,Timeline& timeline,const std::filesystem::path& root,Evidence& evidence,
            const isle::rom::Snapshot& snapshot)
        : application_(runtime),clock_(clock),input_(input),controller_(controller),state_(state),timeline_(timeline),root_(root),
          proof_root_(root/"proof"),e_(evidence),
          snapshot_(snapshot) {
        if(e_.saved_input) {
            if(e_.resume_river) {
                const auto& baseline=e_.saved_input->baseline();
                const auto known=baseline.selected_course();
                const auto unlocked=baseline.unlocked_course();
                require(known && known.value>=3 && unlocked && unlocked.value>=3,
                    "campaign-resume-river requires already legal River access");
                observe_river_gear(baseline,0);
                campaign_trip_={3,isle::private_course::CaptureGoal::photographs,false};
            } else if(e_.resume_volcano) {
                const auto& baseline=e_.saved_input->baseline();
                const auto known=baseline.selected_course();
                const auto unlocked=baseline.unlocked_course();
                require(known && known.value>=2 && unlocked && unlocked.value>=2,
                    "campaign-resume-volcano requires already legal Volcano access");
                campaign_trip_={2,isle::private_course::CaptureGoal::photographs,false};
            } else if(e_.resume_explicit_course>=0) {
                const auto& baseline=e_.saved_input->baseline();
                const auto known=baseline.selected_course();
                const auto unlocked=baseline.unlocked_course();
                require(known && known.value>=static_cast<std::uint32_t>(e_.resume_explicit_course) &&
                    unlocked && unlocked.value>=e_.resume_explicit_course,
                    "campaign-resume-one explicit course requires already known and unlocked access");
                campaign_trip_={e_.resume_explicit_course,isle::private_course::CaptureGoal::photographs,false};
            } else campaign_trip_=campaign_policy_.next(e_.saved_input->baseline());
            require(campaign_trip_.course>=0 && campaign_trip_.course<=6,
                "loaded campaign has no legal next course");
            e_.requested_course=campaign_trip_.course;e_.capture_goal=campaign_trip_.goal;
        }
        if(continuous_campaign(e_)) {
            proof_root_/="trip-0";
            std::filesystem::create_directories(proof_root_);
        }
        if (menu_mode(e_.mode)) {
            menu_probe_=std::make_unique<isle::private_post_course::Probe>(
                isle::private_post_course::Controller{&controller_,[](void* owner,std::uint16_t buttons,std::int8_t x,std::int8_t y) noexcept {
                    auto& control=*static_cast<SoftwareController*>(owner);
                    control.buttons=buttons;control.stick_x=x;control.stick_y=y;
                }},root_/"proof");
            e_.menu_probe=menu_probe_.get();
        }
        if (e_.mode==Mode::native_course && !e_.rainbow_retry.requested) bind_course_probe();
        timeline_.bind(clock_,application_);
        timeline_.display_owner=this;
        timeline_.display_service=[](void* owner) noexcept {
            auto& scenario=*static_cast<Scenario*>(owner);
            try { scenario.consume_frame({},false);scenario.present();return ISLE_GAME_OK; }
            catch (const std::exception& error) {
                std::snprintf(scenario.display_failure_.data(),scenario.display_failure_.size(),"%s",error.what());
                return ISLE_GAME_INVALID_STATE;
            } catch (...) {
                std::snprintf(scenario.display_failure_.data(),scenario.display_failure_.size(),"unknown actual display failure");
                return ISLE_GAME_INVALID_STATE;
            }
        };
    }
    ~Scenario() {e_.menu_probe=nullptr;e_.course_probe=nullptr;timeline_.display_service=nullptr;timeline_.display_owner=nullptr;}
    void open_course_log() {
        if (e_.mode==Mode::course) {
            course_log_.open(root_/"proof"/"course-source.tsv");
            course_log_ << "beach_update\tactual_retrace\tlifecycle\tsource_running\tscene_ready\toriginal_scene_end_reason\toriginal_intro_animation_terminal"
                "\tinput_disabled\ttutorial_enabled\tsource_finish_flag\tdirection\tzoom_target\tphoto_cooldown"
                "\troll_photos\tqualifying_photos\tmove_time\tmove_speed\tposition_x\tposition_y\tposition_z"
                "\tplayer_flags\tmessage_printed\tmessage_interactive\tsource_buttons\tsource_pressed\tsource_stick_x\tsource_stick_y"
                "\tending_sound\toutro_cart_present\toutro_terminal\tnext_owned_buttons\tnext_owned_stick_x\tnext_owned_stick_y\n";
            require(bool(course_log_),"predeclared actual course source ledger could not be opened");
        }
        if (!post_course_mode(e_)) return;
        post_log_.open(proof_root_/"post-course-source.tsv");
        constexpr std::string_view header=
            "kind\tserial\tupdate\tretrace\tstage\tE4\tE8\tEC\tF0\tslot\tphoto_cursor\tmarked\tlive_marked"
            "\tmark_roll\tspecies\tselected_roll\tselected_species\tselected_revision\tscored\tscore\tphase\tskip\tassessment\tcaptures\treports\treport_score"
            "\treport_slot\tidentity\tstatus\tsource_status\trequested_buttons\trequested_y\tpublished_buttons\tpublished_pad"
            "\tpublished_released\tpublished_y\tconsumed_current\tconsumed_pressed\tpulse\tsummary_serial\twidth\theight\tvisible"
            "\tphoto_x\tphoto_y\tphoto_attr\tobservations\n";
        static_assert(header.size()<=512);
        post_log_ << header;e_.post.rows=1;
        require(bool(post_log_),"predeclared post-course ledger could not be opened");
    }
    void run() try {
        open_course_log();
        timeline_.progress.set_deadline(Time::now()+std::chrono::seconds(
            e_.volcano_music_only?240:e_.rainbow_retry.requested?360:e_.full_campaign?86400:e_.mode==Mode::course?7200:1800),
            "actual application wall deadline expired; no scene completion claimed");
        while (!stop_requested_) {
            require(!timeline_.progress.deadline_expired(),"actual application wall deadline expired; no scene completion claimed");
            timeline_.progress.set_policy({true,backpressure_==Backpressure::normal,
                application_.scene_active(),backpressure_!=Backpressure::accumulating,true});
            const auto tick=timeline_.advance(true);
            acquire(tick);
            if (application_.scene_active() && !clock_.stopping() && !clock_.stopped()) {
                if (backpressure_==Backpressure::accumulating) {
                    batch_+=tick.count;
                    if (batch_>=8) {
                        offer(batch_);e_.coalesced_ticks=batch_;backpressure_=Backpressure::offered;
                    }
                }
            }
            const auto before=clock_.stats();
            const bool pumped=application_.pump(Timeline::raw(tick));
            require(pumped && application_.error()==ISLE_GAME_OK,application_.message());
            require(!e_.menu_failure[0],e_.menu_failure.data());
            inspect_entry();
            const auto after=clock_.stats();
            require(after.updates>=before.updates && after.updates-before.updates<=1,
                "one Runtime pump manufactured catch-up Source updates");
            if (after.updates!=before.updates) observe_update();
            if (e_.mode==Mode::course) observe_course();
            inspect_backpressure(tick);
            consume_frame(tick);
            present();
            if(e_.native_failure_triggered) {
                application_.request_stop();
                require(application_.pump(Timeline::raw(tick)) && !application_.stopped() &&
                    application_.scene_active() && application_.completed_frame().ordinal==held_frame_ordinal_,
                    "live Rainbow cancellation bypassed the caller's actual completed frame");
                e_.stop_while_held=true;
                throw std::runtime_error("expected live Rainbow consumer failure while a completed frame is held");
            }
            e_.main_music|=timeline_.audio.session().bgm_playing(0);
            require(!application_.stopped(),"Runtime stopped before real Beach ingress/consumer shutdown request");
            if(e_.volcano_music_only && e_.volcano_restored_update) finish_volcano_music();
            (void)timeline_.progress.idle();
        }
        if(e_.saved_input) {
            require(!e_.unseeded_profile && !e_.authored_course_profile && !e_.authored_menu_inputs &&
                e_.boot_loaded_input && e_.initial_continue && !e_.menu_result &&
                !e_.name_confirming && !e_.name_confirmed && !e_.captured[3] &&
                !e_.updates[2] && !e_.frames[2] && !e_.presentations[2] &&
                e_.initial_title_retirements==1 && e_.initial_title_result==11 &&
                e_.initial_title_notices==2 && e_.initial_oak_retirements==1 &&
                e_.initial_oak_result>=0 && e_.initial_oak_result<=6 &&
                e_.oak_result && campaign_trip_frozen_ && campaign_trip_archived_ &&
                !e_.course_probe && !course_probe_ && !photo_batch_.count() &&
                (e_.resume_one?(e_.campaign_trips==1 && !e_.full_campaign && !e_.campaign_complete):
                    (e_.full_campaign && e_.campaign_trips>0 && e_.campaign_complete &&
                        e_.post.credits_serial && e_.post.credits_argument==18 && e_.post.credits_joined)) &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.input_hold_audio && e_.main_music && e_.campaign_frames && e_.campaign_presentations &&
                e_.captured[0] && e_.captured[1] && e_.captured[2] && e_.captured[4],
                "loaded campaign lacks real Boot/Title exit11/notice2/Oak11/new saved ride/Title or claims fresh Name evidence");
            for(const std::size_t n:{0u,1u,3u})
                require(e_.updates[n] && e_.frames[n] && e_.presentations[n],
                    "loaded campaign lost genuine Boot/Title/initial Oak updates or presentation");
            validate_saved_continuation();
            return;
        }
        if(e_.full_campaign) {
            require(e_.unseeded_profile && !e_.authored_course_profile && e_.campaign_complete &&
                e_.campaign_trips>1 && campaign_trip_frozen_ && campaign_trip_archived_ &&
                !e_.course_probe && !course_probe_ && !photo_batch_.count() &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result &&
                e_.input_hold_audio && e_.main_music && e_.campaign_frames && e_.campaign_presentations &&
                e_.post.credits_serial && e_.post.credits_argument==18 && e_.post.credits_joined &&
                std::all_of(e_.captured.begin(),e_.captured.begin()+5,[](bool value){return value;}),
                "one-profile campaign lacks natural rewards, six signs, Mew, complete credits or joined trip proof");
            for(std::size_t n=0;n<4;++n)
                require(e_.updates[n] && e_.frames[n] && e_.presentations[n],
                    "one-profile campaign lost its genuine Boot/Title/Name/first Oak ingress");
            validate_saved_continuation();
            return;
        }
        if(e_.campaign_retained) {
            require(e_.unseeded_profile && !e_.authored_course_profile && !e_.full_campaign &&
                !e_.campaign_complete && e_.retained_save_verified && e_.campaign_trips==2 &&
                campaign_trip_frozen_ && campaign_trip_archived_ && campaign_finished_course_==0 &&
                !e_.course_probe && !course_probe_ && !photo_batch_.count() &&
                e_.post.batch_count==1 && e_.post.batch_selected==1 && e_.post.batch_reported==0 &&
                e_.post.batch_assessed==1 && e_.post.batch_retained==1 && e_.post.retained_old_confirmed_a &&
                e_.post.report_before==e_.retained_first_reports &&
                e_.post.report_after==e_.retained_first_reports &&
                e_.post.score_before==e_.retained_first_score && e_.post.score_after==e_.retained_first_score &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result &&
                e_.input_hold_audio && e_.main_music && e_.campaign_frames && e_.campaign_presentations &&
                std::all_of(e_.captured.begin(),e_.captured.begin()+5,[](bool value){return value;}),
                "bounded retained qualification lacks two genuine saved Beach trips and an exact A-confirmed old Report");
            for(std::size_t n=0;n<4;++n)
                require(e_.updates[n] && e_.frames[n] && e_.presentations[n],
                    "retained qualification lost genuine Boot/Title/Name/first Oak ingress");
            validate_saved_continuation();
            return;
        }
        if(e_.campaign_empty) {
            require(e_.authored_course_profile && !e_.unseeded_profile && !e_.full_campaign &&
                !e_.campaign_complete && e_.empty_save_verified && e_.campaign_trips==1 && e_.entries==7 &&
                campaign_trip_frozen_ && campaign_trip_archived_ && campaign_finished_course_==3 &&
                e_.capture_goal==isle::private_course::CaptureGoal::photographs &&
                e_.post.natural_empty && e_.post.empty_reports_unchanged &&
                !e_.course_probe && !course_probe_ && !photo_batch_.count() &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result &&
                e_.input_hold_audio && e_.main_music && e_.campaign_frames && e_.campaign_presentations &&
                std::all_of(e_.captured.begin(),e_.captured.begin()+5,[](bool value){return value;}),
                "authored River empty-flow isolation lacks its one genuine empty ride and unchanged acknowledged Save");
            for(std::size_t n=0;n<4;++n)
                require(e_.updates[n] && e_.frames[n] && e_.presentations[n],
                    "empty-flow isolation lost genuine Boot/Title/Name/first Oak ingress");
            validate_saved_continuation();
            return;
        }
        if(e_.volcano_music_only) {
            require(e_.volcano_music_cancel && course_probe_->volcano_music_restored() &&
                e_.volcano_pcm_after_synthesis>0 && e_.entries==5 && !e_.course_api_completed &&
                e_.authored_course_profile && e_.oak_result && e_.course_frames>0 && e_.course_presentations>0 &&
                e_.boot_complete && e_.menu_result && e_.name_confirmed,
                "focused Volcano proof lacks genuine ingress, all three music stages or downstream audio progress");
            return;
        }
        if (e_.rainbow_retry.requested) {
            const auto& retry=e_.rainbow_retry;
            require(e_.entries==6 && e_.authored_course_profile && e_.boot_complete && e_.menu_result &&
                e_.name_confirmed && e_.oak_result && retry.retirements==1 && retry.detached && retry.fresh_detector &&
                retry.entry[0].presented && retry.entry[1].presented && retry.held_frame>retry.entry[1].presented &&
                e_.frame_hold && e_.stop_while_held && e_.frame_hold_ticks>=8 && e_.frame_hold_audio>0,
                "Rainbow Retry/second-owner held STOPPED proof incomplete");
            return;
        }
        if (e_.mode==Mode::native_course) {
            require((e_.campaign_first_unlock?(e_.unseeded_profile && !e_.authored_course_profile):e_.authored_course_profile) &&
                e_.course_api_completed && course_probe_->completed() &&
                e_.entries==(e_.empty_course?6u:e_.returned_oak_cancel?8u:e_.post.credits_serial?10u:9u) &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result &&
                e_.input_hold_audio>0 && e_.main_music && e_.course_frames>0 && e_.course_presentations>0 &&
                std::all_of(e_.captured.begin(),e_.captured.begin()+5,[](bool value){return value;}),
                "actual natural course/Original expected9-or-empty13/admission proof incomplete");
            for(std::size_t n=0;n<4;++n)
                require(e_.updates[n]>0 && e_.frames[n]>0 && e_.presentations[n]>0,
                    "native course qualification lost genuine original Boot/Title/Name/Oak ingress");
            if (!e_.empty_course) validate_post_course();
            if (!e_.empty_course && !e_.returned_oak_cancel) validate_saved_continuation();
            if(e_.campaign_first_unlock)validate_first_unlock();
            return;
        }
        if (menu_mode(e_.mode)) {
            require(e_.authored_menu_inputs && (e_.menu_qualified&menu_target(e_.mode))==menu_target(e_.mode) &&
                e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
                e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result &&
                e_.input_hold_audio>0 && e_.main_music && e_.menu_frames>0 && e_.menu_presentations>0 &&
                std::all_of(e_.captured.begin(),e_.captured.begin()+5,[](bool value){return value;}),
                "authored-save original Manager menu/credits route lacks real Source/UI/return/presentation evidence");
            for (std::size_t n=0;n<4;++n)
                require(e_.updates[n]>0 && e_.frames[n]>0 && e_.presentations[n]>0,
                    "menu qualification lost genuine original Boot/Title/Name/Oak ingress");
            return;
        }
        require(e_.entries==(e_.mode==Mode::course?9u:scene_count) && e_.cold_stop && e_.blocked_claim && e_.resumed_claim && e_.boot_wait && e_.boot_complete &&
            e_.menu_result && e_.name_confirming && e_.name_confirmed && e_.oak_result && e_.frame_hold &&
            (e_.mode==Mode::course || e_.mode==Mode::beach_magikarp_local_copy || e_.stop_while_held) &&
            e_.input_hold_audio>0 && e_.frame_hold_audio>0 && e_.beach_camera_changes>0 && e_.main_music &&
            std::all_of(e_.captured.begin(),e_.captured.end(),[](bool value){return value;}),
            "actual application source/UI/backpressure/window/audio acceptance evidence is incomplete");
        for (std::size_t n=0;n<scene_count;++n)
            require(e_.updates[n]>0 && e_.frames[n]>0 && e_.presentations[n]>0,
                "an original Manager scene lacked genuine Source updates, canonical draws or copied LUS presentation");
        if(e_.mode==Mode::beach_magikarp_local_copy)
            require(e_.magikarp_copy.proven,"local-copy regression stopped without the actual native factory/postcopy proof");
        if (e_.mode==Mode::course) {
            const auto& c=e_.course;
            const bool complete=c.intro_seen && c.intro_finished && c.tutorial_seen && c.tutorial_input_released &&
                c.tutorial_followup_seen && c.tutorial_followup_cleared && c.tutorial_stick_after_message &&
                c.photos==4 && c.qualifying_photos>=3 && c.shutter_presses==4 && c.movement_changes>0 && c.stick_updates>0 &&
                c.outro_seen && c.ending_sound_seen && c.ending_cart_wait_seen && c.ending_cart_terminal_seen &&
                c.retiring_seen && c.post_scene_verified && c.retirement_callbacks==1 &&
                c.next_serial>c.retired_entry_serial && e_.post.returned && c.source_rows>0 &&
                std::all_of(c.phases.begin(),c.phases.end(),[](std::uint64_t count){return count>0;}) &&
                std::all_of(c.captured.begin(),c.captured.end(),[](bool value){return value;});
            if (!complete) {
                std::cerr << "incomplete original course evidence: intro=" << c.intro_seen << '/' << c.intro_finished
                    << " tutorial=" << c.tutorial_seen << '/' << c.tutorial_input_released << '/'
                    << c.tutorial_followup_seen << '/' << c.tutorial_followup_cleared << '/' << c.tutorial_stick_after_message
                    << " photos=" << c.photos << " qualifying=" << c.qualifying_photos << " shutters=" << c.shutter_presses
                    << " movement=" << c.movement_changes << " sticks=" << c.stick_updates
                    << " outro=" << c.outro_seen << " ending_sound_wait_terminal=" << c.ending_sound_seen << '/'
                    << c.ending_cart_wait_seen << '/' << c.ending_cart_terminal_seen
                    << " retiring=" << c.retiring_seen << " verified=" << c.post_scene_verified
                    << " retirement_callbacks=" << c.retirement_callbacks
                    << " next=" << c.next_serial << '/' << static_cast<int>(c.next_operation) << '/' << c.next_argument
                    << " retired=" << c.retired_entry_serial << '/' << c.retired_result << '/' << c.retired_output_scene
                    << " end_reason=" << c.retired_end_reason
                    << " post_return=" << e_.post.returned
                    << " source_rows=" << c.source_rows << " phases=";
                for (auto count:c.phases) std::cerr << count << ',';
                std::cerr << " captures=";
                for (auto captured:c.captured) std::cerr << captured << ',';
                std::cerr << " focus=" << c.focus_present << '/' << c.focus_subject << '/' << c.focus_qualified
                    << " zoom_ready=" << c.zoom_ready << " cooldown_ready=" << c.shutter_ready << '\n';
                throw std::runtime_error("complete original Beach/tutorial/photos/travel/ending/post-scene retirement evidence is incomplete");
            }
            validate_post_course();
            validate_saved_continuation();
            course_log_.flush();
            require(bool(course_log_),"actual course source ledger write failed");
        }
    }
    catch (const std::exception& error) {
        throw std::runtime_error(std::string(error.what())+"; "+post_diagnostic()+
            (display_failure_[0]?std::string("; display failure=")+display_failure_.data():std::string{}));
    }
private:
    enum class Backpressure { accumulating,offered,claimed,normal };
    struct Display {
        std::size_t scene=0;
        int capture=-1,course_capture=-1,post_capture=-1;
        std::uint64_t frame=0;
        std::int32_t menu_argument=0;
        std::uint64_t menu_digest=0;
        bool menu_varied=false;
        bool rainbow_gameplay=false;
        std::int32_t native_course=-1;
        std::uint64_t entry_serial=0;
        bool oak_ready=false;
        bool title_ready=false;
        int batch_mark=-1;
    };
    app::Runtime& application_;
    h::GtlClock& clock_;
    in::Service& input_;
    SoftwareController& controller_;
    isle::game::State& state_;
    Timeline& timeline_;
    const std::filesystem::path& root_;
    std::filesystem::path proof_root_;
    Evidence& e_;
    const isle::rom::Snapshot& snapshot_;
    std::unique_ptr<isle::private_course::Probe> course_probe_;
    std::unique_ptr<isle::private_post_course::Probe> menu_probe_;
    std::uint64_t menu_visit_updates_=0;
    unsigned gallery_title_stage_=0;
    std::uint64_t gallery_title_stable_=0;
    int menu_oak_phase_=-1,menu_oak_slot_=-1;
    std::uint64_t oak_input_updates_=0,oak_hold_until_=0,oak_next_command_=0;
    Backpressure backpressure_=Backpressure::accumulating;
    in::ReadToken held_read_{};
    std::uint64_t last_read_serial_=0,batch_=0,claim_ordinal_=0,claim_audio_=0;
    std::uint64_t last_entry_=0,last_frame_entry_=0,last_frame_ordinal_=0,stable_update_=0;
    std::size_t scene_=0;
    unsigned menu_stage_=0,name_stage_=0,oak_stage_=0;
    isle::save::GameSession* persistent_save_=nullptr;
    const isle::save::GameOpenResult* initialization_=nullptr;
    std::array<std::uint8_t,16> confirmed_name_{};
    bool saved_name_=false,stop_requested_=false,holding_frame_=false,have_camera_=false;
    std::array<float,6> last_camera_{};
    std::uint64_t held_frame_ordinal_=0,held_digest_=0,held_ordinal_=0,held_audio_=0;
    h::ClockStats held_stats_{};
    std::optional<Display> display_;
    std::ofstream course_log_;
    std::ofstream post_log_;
    enum class PostStage {
        choose,locate_photo,marked_presentation,filter_unwind,outer_grid,menu_refresh,select_oak,
        await_confirmation,confirm,photo_intro,assessment_hold,assess,summary_hold,photo_finish,oak_admitted
    };
    enum class PostPulse { ready,pressed,releasing };
    PostStage post_stage_=PostStage::choose;
    PostPulse post_pulse_=PostPulse::ready;
    isle::private_campaign::PhotoBatch photo_batch_;
    std::size_t batch_mark_=0;
    std::uint64_t course_epoch_=0;
    enum class RetryInput { gameplay, pause, down_one, rearm_one, down_two, rearm_two, confirm, exiting };
    RetryInput retry_input_=RetryInput::gameplay;
    std::array<std::array<std::byte,0x3a0>,2> retry_headers_{};
    std::uintptr_t retry_photos_identity_=0;
    int retry_roll_count_=-1;
    enum class CampaignStage { ingress,course,camera,photo,oak,select_course,credits,title,resume_oak };
    CampaignStage campaign_stage_=CampaignStage::ingress;
    isle::private_campaign::CampaignPolicy campaign_policy_;
    isle::private_campaign::CampaignTrip campaign_trip_{0,isle::private_course::CaptureGoal::photographs,false};
    bool campaign_trip_frozen_=false,campaign_trip_archived_=false,campaign_next_prepared_=false;
    int campaign_finished_course_=-1;
    unsigned campaign_title_stage_=0;
    std::uint64_t campaign_title_stable_=0;
    isle::save::GameSnapshot campaign_committed_{};
    isle::save::GameSnapshot retained_first_committed_{};
    isle::save::GameSnapshot empty_report_baseline_{};
    bool campaign_route_finished() const noexcept {
        return e_.resume_one?campaign_trip_frozen_:e_.full_campaign?e_.campaign_complete:
            e_.campaign_empty?e_.empty_save_verified:e_.retained_save_verified;
    }
    void validate_retained_profile(const isle::save::GameSnapshot& current) const {
        require(retained_first_committed_ && current,"retained qualification lacks its first acknowledged Save baseline");
        for(std::size_t slot=0;slot<ISLE_PHOTO_REPORT_CAPACITY;++slot) {
            const auto before=retained_first_committed_.photo_present(isle::save::PhotoSet::report,slot);
            const auto after=current.photo_present(isle::save::PhotoSet::report,slot);
            require(before && after && before.value==after.value,
                "retained qualification added or removed a first-trip saved Report");
            if(!before.value)continue;
            const auto before_score=retained_first_committed_.report_score(slot),after_score=current.report_score(slot);
            const auto before_photo=retained_first_committed_.photo(isle::save::PhotoSet::report,slot);
            const auto after_photo=current.photo(isle::save::PhotoSet::report,slot);
            require(before_score && after_score && before_score.value==after_score.value &&
                before_photo && after_photo && before_photo.value.size()==isle::save::game_photo_bytes &&
                after_photo.value.size()==isle::save::game_photo_bytes &&
                std::equal(before_photo.value.begin(),before_photo.value.end(),after_photo.value.begin()),
                "retained qualification changed first-trip saved Report bytes or score");
        }
    }
    void validate_empty_reports(const isle::save::GameSnapshot& current) const {
        require(empty_report_baseline_ && current,"natural empty Save lacks its actual Report baseline");
        for(std::size_t slot=0;slot<ISLE_PHOTO_REPORT_CAPACITY;++slot) {
            const auto before_present=empty_report_baseline_.photo_present(isle::save::PhotoSet::report,slot);
            const auto after_present=current.photo_present(isle::save::PhotoSet::report,slot);
            const auto before_score=empty_report_baseline_.report_score(slot),after_score=current.report_score(slot);
            const auto before_photo=empty_report_baseline_.photo(isle::save::PhotoSet::report,slot);
            const auto after_photo=current.photo(isle::save::PhotoSet::report,slot);
            require(before_present && after_present && before_present.value==after_present.value &&
                before_score && after_score && before_score.value==after_score.value &&
                before_photo && after_photo && before_photo.value.size()==isle::save::game_photo_bytes &&
                after_photo.value.size()==isle::save::game_photo_bytes &&
                std::equal(before_photo.value.begin(),before_photo.value.end(),after_photo.value.begin()),
                "natural empty Save added, removed or changed canonical Report bytes or scores");
        }
    }
    bool allow_natural_empty_course() const noexcept {
        return !e_.resume_river && (e_.empty_course ||
            ((e_.full_campaign || e_.campaign_empty || e_.saved_input) && e_.requested_course<6 &&
                (e_.capture_goal==isle::private_course::CaptureGoal::photographs ||
                 e_.capture_goal==isle::private_course::CaptureGoal::progression)));
    }
    bool assessment_visible_=false,summary_ready_=false,intro_ready_=false;
    std::array<char,256> display_failure_{};
    void bind_course_probe() {
        course_probe_=std::make_unique<isle::private_course::Probe>(e_.requested_course,
            isle::private_post_course::Controller{this,[](void* owner,std::uint16_t buttons,std::int8_t x,std::int8_t y) noexcept {
                auto& scenario=*static_cast<Scenario*>(owner);
                if(scenario.e_.campaign_empty && (buttons&button_a)) {
                    ++scenario.e_.empty_suppressed_a;
                    buttons=static_cast<std::uint16_t>(buttons&~button_a);
                }
                auto& control=scenario.controller_;
                control.buttons=buttons;control.stick_x=x;control.stick_y=y;
            }},proof_root_,e_.empty_course?isle::private_course::CaptureGoal::empty_roll:e_.capture_goal,
            state_,allow_natural_empty_course());
        e_.course_probe=course_probe_.get();
    }
    void freeze_campaign_trip() {
        if(campaign_trip_frozen_)return;
        auto& p=e_.post;
        require(e_.course_api_completed && course_probe_ && course_probe_->completed() &&
            p.oak_saved && p.committed && p.save_generation>p.save_generation_before &&
            p.oak_presented && p.oak_frames && p.oak_presentations &&
            (!display_ || (display_->native_course<0 && display_->batch_mark<0)),
            "campaign trip lacks a completed course, acknowledged save or drained raw-photo presentation");
        if(e_.resume_river)require(e_.requested_course==3 && photo_batch_.count() &&
            e_.river_source_score>0 && e_.river_report_stages==15,
            "strict River ride cannot qualify an empty or no-better return");
        if(photo_batch_.count())validate_post_course();
        else {
            require(!p.serial[1] && !p.retirements[1] && !p.batch_count && !p.batch_marked &&
                !p.batch_selected && !p.batch_reported && !p.batch_assessed && !p.batch_retained &&
                p.report_after==p.report_before && p.score_after==p.score_before &&
                (p.natural_empty?(!p.serial[0] && !p.retirements[0] && course_probe_->empty_completed() &&
                    p.empty_reports_unchanged):
                    (p.serial[0] && p.joined[0] && p.results[0]==13 && p.retirements[0]==1 &&
                        p.intro_presented && p.confirmation_seen && !p.live_marked)),
                "campaign no-assessment return invented Camera/Photo, Report changes or a nonempty Camera queue");
            post_log_.flush();
            require(bool(post_log_),"campaign no-assessment ledger write failed");
        }
        campaign_finished_course_=e_.requested_course;
        if(e_.full_campaign || e_.saved_input)campaign_policy_.completed(campaign_finished_course_);
        campaign_committed_=p.committed;
        if(e_.full_campaign)e_.campaign_complete=campaign_policy_.complete(campaign_committed_);
        if(e_.campaign_empty) {
            require(p.natural_empty && p.empty_reports_unchanged && campaign_finished_course_==3 &&
                !e_.campaign_trips,"authored empty-flow isolation exceeded one genuine empty River trip");
            e_.empty_save_verified=true;
        }
        if(e_.campaign_retained) {
            require(campaign_finished_course_==0 && e_.campaign_trips<2,
                "bounded retained qualification left Beach or exceeded two trips");
            if(!e_.campaign_trips) {
                require(p.report_before==0 && p.score_before==0 && p.batch_count &&
                    p.batch_reported==p.batch_count && !p.batch_retained && p.report_after>0 && p.score_after>0,
                    "retained qualification first trip lacks genuine new Reports in acknowledged Save");
                retained_first_committed_=p.committed;
                e_.retained_first_reports=p.report_after;e_.retained_first_score=p.score_after;
                e_.retained_first_generation=p.save_generation;
            } else {
                require(p.batch_count==1 && p.batch_selected==1 && p.batch_reported==0 &&
                    p.batch_assessed==1 && p.batch_retained==1 && p.retained_old_confirmed_a &&
                    p.save_generation>e_.retained_first_generation,
                    "retained qualification second Save lacks one actual A-confirmed old-image assessment");
                photo_batch_.validate_retained_save(p.committed);
                validate_retained_profile(p.committed);
                e_.retained_save_verified=true;
            }
        }
        e_.natural_known=static_cast<int>(campaign_committed_.selected_course().value);
        e_.natural_unlocked=campaign_committed_.unlocked_course().value;
        // The next Source constructor resets and reuses the roll before its
        // Manager entry can be inspected. Remove every old raw observer now.
        e_.course_probe=nullptr;
        course_probe_.reset();
        photo_batch_.reset();
        campaign_trip_frozen_=true;
    }
    void prepare_campaign_trip() {
        require(campaign_trip_frozen_ && !campaign_route_finished(),
            "campaign continuation preceded frozen proof or followed its complete saved profile");
        const auto saved=state_.save()->snapshot();
        require(bool(saved),"campaign next-course canonical observations unavailable");
        if(e_.campaign_retained) {
            require(retained_first_committed_ && campaign_finished_course_==0 && e_.campaign_trips<=1,
                "bounded retained qualification cannot schedule another Beach before its first acknowledged Save");
            campaign_trip_={0,isle::private_course::CaptureGoal::photographs,false};
        } else campaign_trip_=campaign_policy_.next(saved.value);
        require(campaign_trip_.course>=0 && campaign_trip_.course<=6,
            "incomplete campaign has no legal actual next course");
        e_.requested_course=campaign_trip_.course;e_.capture_goal=campaign_trip_.goal;
        campaign_next_prepared_=true;
    }
    void archive_campaign_trip() {
        if(campaign_trip_archived_)return;
        const auto& p=e_.post;
        require(campaign_trip_frozen_ && p.oak_joined && p.oak_retirements==1 &&
            p.oak_saved && p.oak_exit_observed && p.committed,
            "campaign handoff lacks the outgoing saved Oak's actual retirement receipt");
        std::ofstream journey(root_/"proof"/"campaign-journey.tsv",std::ios::app);
        if(!e_.campaign_trips)
            journey<<"trip\tcourse\tcourse_epoch\tCamera_serial\tPhoto_serial\tOak_serial\tOak_result"
                "\tOak_retirements\tgeneration\tknown\tunlocked\tReports\tReport_score\tpublished\tretained\treturn_kind\texact_empty_Reports\n";
        journey<<e_.campaign_trips<<'\t'<<campaign_finished_course_<<'\t'<<course_epoch_<<'\t'
            <<p.serial[0]<<'\t'<<p.serial[1]<<'\t'<<p.oak_serial<<'\t'<<p.oak_result<<'\t'
            <<p.oak_retirements<<'\t'<<p.save_generation<<'\t'<<p.committed.selected_course().value<<'\t'
            <<p.committed.unlocked_course().value<<'\t'<<p.report_after<<'\t'<<p.score_after<<'\t'
            <<p.batch_reported<<'\t'<<p.batch_retained<<'\t'
            <<(p.natural_empty?"direct_natural_empty_course13":
                p.serial[0] && !p.serial[1]?"nonempty_Camera_no_better_Report13":"nonempty_Photo_assessment13")
            <<'\t'<<p.empty_reports_unchanged<<'\n';
        journey.close();require(bool(journey),"campaign value-only retirement journal write failed");
        ++e_.campaign_trips;e_.campaign_updates+=e_.course_updates;
        e_.campaign_frames+=e_.course_frames;e_.campaign_presentations+=e_.course_presentations;
        e_.new_published_reports+=p.batch_reported;e_.new_retained_assessments+=p.batch_retained;
        campaign_trip_archived_=true;
        std::cout<<"campaign_trip_saved trip="<<e_.campaign_trips<<" course="<<campaign_finished_course_
            <<" generation="<<p.save_generation<<" known="<<p.committed.selected_course().value
            <<" unlocked="<<p.committed.unlocked_course().value<<" complete="<<e_.campaign_complete<<std::endl;
    }
    void inspect_campaign_entry(const app::RuntimeView& view) {
        const auto entry=*view.entry;
        auto& p=e_.post;
        require(entry.serial>last_entry_ && state_.initialized() && state_.save()==persistent_save_ &&
            state_.save_initialization()==initialization_ &&
            clock_.stats().submissions==clock_.stats().terminals,
            "campaign Manager handoff changed canonical owners or bypassed GPU retirement");
        if(native_course_operation(entry.operation)) {
            const bool first=campaign_stage_==CampaignStage::ingress;
            require(entry.argument==static_cast<std::uint32_t>(e_.requested_course) &&
                (first?(e_.saved_input?(e_.entries==3 && e_.oak_result &&
                    e_.initial_oak_retirements==1 && e_.initial_oak_result==e_.requested_course):
                    (e_.entries==4 && e_.oak_result)):
                    ((campaign_stage_==CampaignStage::select_course || campaign_stage_==CampaignStage::resume_oak) &&
                        campaign_next_prepared_ && p.oak_joined && p.oak_retirements==1 &&
                        p.oak_result==e_.requested_course)),
                "campaign next course lacks actual confirmed Oak result and retirement");
            if(first && !e_.saved_input)flag16(true);
            else if(first) {
                require(e_.boot_loaded_input && e_.initial_continue && e_.captured[4],
                    "loaded first course bypassed its actual Continue/Oak presentation");
                if(e_.resume_river) {
                    const auto saved=state_.save()->snapshot();
                    require(bool(saved),"River actual course entry snapshot unavailable");
                    observe_river_gear(saved.value,0);
                    require(view.river &&
                        e_.river_objective==isle::private_campaign::RiverPhotoObjective::none,
                        "strict River objective must freeze once at actual River entry");
                    // Photos is an independent application borrow at entry, before
                    // the first Probe update or capture. Report publication must
                    // never cause another choice during this ride.
                    e_.river_objective=isle::private_campaign::choose_river_photo_objective(view.river->photos());
                    require(e_.river_objective!=isle::private_campaign::RiverPhotoObjective::none,
                        "strict River requires a missing canonical objective Report");
                }
            }
            else {
                archive_campaign_trip();
                p={};e_.course_updates=e_.course_frames=e_.course_presentations=0;
                e_.course_api_completed=false;
                post_stage_=PostStage::choose;batch_mark_=0;
                assessment_visible_=summary_ready_=intro_ready_=false;
                proof_root_=root_/"proof"/("trip-"+std::to_string(e_.campaign_trips));
                std::filesystem::create_directories(proof_root_);
                post_log_.close();post_log_.clear();open_course_log();
                campaign_trip_frozen_=campaign_trip_archived_=campaign_next_prepared_=false;
                bind_course_probe();
            }
            course_epoch_=entry.serial;campaign_stage_=CampaignStage::course;scene_=scene_count+2;
            course_probe_->update(view,0);
        } else if(entry.operation==ISLE_APPLICATION_ENTRY_CAMERA_CHECK && entry.argument==9 && view.post) {
            require(campaign_stage_==CampaignStage::course && course_probe_,
                "campaign Camera admission has no active course observer");
            course_probe_->update(view,e_.course_updates);
            require(course_probe_->completed(),"campaign Camera preceded the genuine joined course result9");
            e_.course_api_completed=true;p.serial[0]=entry.serial;
            read_report(p.report_before,p.score_before);read_report(p.report_after,p.score_after);
            campaign_stage_=CampaignStage::camera;scene_=scene_count;post_stage_=PostStage::choose;
        } else if(entry.operation==ISLE_APPLICATION_ENTRY_PHOTO_CHECK && entry.argument==15 && view.post) {
            require(campaign_stage_==CampaignStage::camera && p.joined[0] && p.results[0]==15 &&
                p.retirements[0]==1 && photo_batch_.count(),
                "campaign Photo admission lacks a real nonempty retired Camera selection");
            p.serial[1]=entry.serial;campaign_stage_=CampaignStage::photo;
            scene_=scene_count+1;post_stage_=PostStage::photo_intro;
        } else if(entry.operation==ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument==13 && view.oak) {
            if(campaign_stage_==CampaignStage::title) {
                require(!campaign_route_finished() && campaign_trip_archived_ &&
                    p.title_retirements==1 && p.title_result==13,
                    "campaign resumed Title without its actual Continue13 retirement receipt");
                p={};prepare_campaign_trip();campaign_stage_=CampaignStage::resume_oak;
            } else {
                if(campaign_stage_==CampaignStage::course) {
                    require(course_probe_ && allow_natural_empty_course() && !photo_batch_.count() &&
                        !p.serial[0] && !p.serial[1] && !p.batch_count,
                        "direct campaign Oak13 lacks optional-empty authority or invented post-course owners");
                    course_probe_->update(view,e_.course_updates);
                    require(course_probe_->completed() && course_probe_->empty_completed(),
                        "direct campaign Oak13 preceded the genuine joined Source empty result13");
                    e_.course_api_completed=true;p.natural_empty=true;
                    read_report(p.report_before,p.score_before);
                    const auto baseline=state_.save()->snapshot();
                    require(bool(baseline),"natural empty course Report baseline unavailable");
                    empty_report_baseline_=baseline.value;
                }
                require((campaign_stage_==CampaignStage::course && p.natural_empty) ||
                    (campaign_stage_==CampaignStage::photo && p.joined[1] && p.results[1]==13 &&
                        p.retirements[1]==1) ||
                    (campaign_stage_==CampaignStage::camera && !photo_batch_.count() &&
                        p.joined[0] && p.results[0]==13 && p.retirements[0]==1),
                    "campaign Oak13 lacks its real empty course13, Photo13 or no-better-Report Camera13 result");
                campaign_stage_=CampaignStage::oak;p.returned=true;
            }
            p.oak_serial=entry.serial;
            const auto saved=state_.save()->snapshot();
            require(bool(saved),"campaign returned Oak save baseline unavailable");
            p.save_generation_before=saved.value.generation();
            read_report(p.report_after,p.score_after);
            scene_=scene_count+2;post_stage_=PostStage::oak_admitted;
        } else if(view.post && view.post->credits_source() && entry.argument>=17 && entry.argument<=19) {
            require(campaign_stage_==CampaignStage::oak && p.oak_result==static_cast<std::int32_t>(entry.argument),
                "campaign credits argument differs from the actual saved Oak result");
            archive_campaign_trip();p.credits_serial=entry.serial;p.credits_argument=entry.argument;
            campaign_stage_=CampaignStage::credits;scene_=scene_count+3;
        } else {
            require(entry.operation==ISLE_APPLICATION_ENTRY_TITLE && entry.argument==8 && view.startup &&
                ((campaign_stage_==CampaignStage::credits && p.credits_joined && p.credits_result==8) ||
                 (campaign_stage_==CampaignStage::oak && p.oak_result==8)),
                "campaign Title8 lacks its actual saved Oak or joined credits result");
            archive_campaign_trip();p.title_serial=entry.serial;campaign_title_stage_=0;
            campaign_stage_=CampaignStage::title;scene_=scene_count+4;
        }
        ++e_.entries;last_entry_=entry.serial;hold_post_input();post_pulse_=PostPulse::releasing;
        std::cout<<"campaign_Manager_entry serial="<<entry.serial<<" operation="<<int(entry.operation)
            <<" argument="<<entry.argument<<" phase="<<int(campaign_stage_)<<std::endl;
    }
    static const char* post_stage_name(PostStage stage) noexcept {
        constexpr std::array<const char*,15> names{{"choose","locate-photo","marked-presentation","filter-unwind","outer-grid",
            "menu-refresh","select-oak22","await-confirmation","confirm-A","photo-intro",
            "assessment-hold","assess-A","summary-hold","photo-finish-A","Oak13-admitted"}};
        return names[static_cast<std::size_t>(stage)];
    }
    void observe_river_gear(const isle::save::GameSnapshot& saved,std::size_t boundary) {
        if(!e_.resume_river)return;
        int flags=0;
        for(unsigned flag=0;flag<3;++flag) {
            const auto value=saved.player_flag(flag);
            require(bool(value),"River gear observation unavailable");
            if(value.value)flags|=1<<flag;
        }
        e_.river_gear_flags[boundary]=flags;
        require(flags==1,"River Apple-only isolation violated; natural rewards are not cleared");
    }
    void observe_river_reports() {
        if(!e_.resume_river)return;
        require(e_.river_objective!=isle::private_campaign::RiverPhotoObjective::none,
            "strict River Report observation preceded the frozen objective");
        const auto required_species=static_cast<int>(e_.river_objective);
        for(const auto& item:photo_batch_.items()) {
            if(item.planned.species!=required_species)continue;
            require(item.planned.score>0 &&
                item.planned.disposition==isle::private_campaign::PhotoDisposition::publish_new_report &&
                course_probe_ && course_probe_->captured_river_objective_photo(e_.river_objective,
                    item.planned.record.index,item.planned.record.photo,item.captured_digest),
                "River best required-species photo is not a positive new Report from the qualified frozen objective");
            require(!e_.river_capture_digest || e_.river_capture_digest==item.captured_digest,
                "River required-species captured identity changed during assessment");
            e_.river_capture_digest=item.captured_digest;
            e_.river_source_score=item.planned.score;
            e_.river_report_stages=(e_.river_report_stages&8u) | unsigned(item.selected) |
                unsigned(item.assessed)<<1 | unsigned(item.reported)<<2;
            require(!item.reported || (item.assessed && item.report_digest==item.captured_digest),
                "River required-species publication changed exact captured identity");
        }
    }
    void validate_river_saved_report(const isle::save::GameSnapshot& saved) {
        if(!e_.resume_river)return;
        observe_river_reports();
        require(e_.river_source_score>0 && (e_.river_report_stages&7u)==7u,
            "River Save lacks positive exact selected/assessed/published required species");
        const auto required_species=static_cast<int>(e_.river_objective);
        for(const auto& item:photo_batch_.items()) {
            if(item.planned.species!=required_species)continue;
            const auto slot=static_cast<std::size_t>(item.planned.report_index);
            const auto report=saved.photo(isle::save::PhotoSet::report,slot);
            const auto points=saved.report_score(slot);
            std::array<std::byte,isle::save::game_photo_bytes> captured_bytes;
            const auto digest=isle::private_course::photo_identity(*item.planned.record.photo,captured_bytes);
            require(item.marked && item.mark_presented && item.selected && item.assessed && item.reported &&
                item.report_digest==item.captured_digest && digest==e_.river_capture_digest &&
                points && points.value==e_.river_source_score && report &&
                report.value.size()==captured_bytes.size() && report.value[0]==captured_bytes[0] &&
                std::equal(captured_bytes.begin()+2,captured_bytes.end(),report.value.begin()+2),
                "acknowledged River Save changed required-species wire bytes or Source score");
            e_.river_report_stages|=8u;
        }
        require(e_.river_report_stages==15,"River Save missing exact required-species Report");
        observe_river_gear(saved,1);
    }
    void observe_apple_reports() {
        observe_river_reports();
        const bool lapras=e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs;
        if(!lapras && e_.capture_goal!=isle::private_course::CaptureGoal::apple_evolution)return;
        for(const auto& item:photo_batch_.items()) {
            if(lapras?item.planned.species!=131:(item.planned.species!=5 && item.planned.species!=6))continue;
            require(item.planned.score>0 &&
                item.planned.disposition==isle::private_campaign::PhotoDisposition::publish_new_report,
                "required species needs a real positive Camera-scored new Report");
            if(lapras)require(course_probe_ && course_probe_->captured_lapras_late_photo(
                item.planned.record.index,item.planned.record.photo,item.captured_digest),
                "campaign-lapras actual best species131 is not the qualified late capture");
            auto& score=lapras?e_.lapras_source_score:
                e_.apple_source_scores[static_cast<std::size_t>(item.planned.species-5)];
            auto& stages=lapras?e_.lapras_report_stages:
                e_.apple_report_stages[static_cast<std::size_t>(item.planned.species-5)];
            score=item.planned.score;
            stages=(stages&8u) | unsigned(item.selected) | unsigned(item.assessed)<<1 | unsigned(item.reported)<<2;
            require(!item.reported || (item.assessed && item.report_digest==item.captured_digest),
                "required published Report lost its exact captured PhotoBatch identity");
        }
    }
    void validate_apple_saved_reports(const isle::save::GameSnapshot& saved) {
        validate_river_saved_report(saved);
        const bool lapras=e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs;
        if(!lapras && e_.capture_goal!=isle::private_course::CaptureGoal::apple_evolution)return;
        observe_apple_reports();
        for(const auto& item:photo_batch_.items()) {
            if(lapras?item.planned.species!=131:(item.planned.species!=5 && item.planned.species!=6))continue;
            require(item.marked && item.mark_presented && item.selected && item.assessed && item.reported &&
                item.report_digest==item.captured_digest,
                "required Save lacks exact selected/assessed/published captured Reports");
            const auto slot=static_cast<std::size_t>(item.planned.report_index);
            const auto report=saved.photo(isle::save::PhotoSet::report,slot);
            const auto points=saved.report_score(slot);
            std::array<std::byte,isle::save::game_photo_bytes> captured_bytes;
            const auto digest=isle::private_course::photo_identity(*item.planned.record.photo,captured_bytes);
            require(report && report.value.size()==captured_bytes.size() && points &&
                points.value==item.planned.score && digest==item.captured_digest &&
                report.value[0]==captured_bytes[0] &&
                std::equal(captured_bytes.begin()+2,captured_bytes.end(),report.value.begin()+2),
                "acknowledged Save changed a required captured Report or Source score");
            if(lapras)e_.lapras_report_stages|=8u;
            else e_.apple_report_stages[static_cast<std::size_t>(item.planned.species-5)]|=8u;
        }
        require(lapras?e_.lapras_report_stages==15:
            std::all_of(e_.apple_report_stages.begin(),e_.apple_report_stages.end(),
                [](unsigned stages){return stages==15;}),
            "acknowledged Save is missing an exact positive required Report");
    }
    void validate_post_course() {
        const auto& p=e_.post;
        require(photo_batch_.count()>0 && photo_batch_.marked_count()==photo_batch_.count() &&
            photo_batch_.selected_count()==photo_batch_.count() && photo_batch_.assessed_count()==photo_batch_.count() &&
            std::all_of(photo_batch_.items().begin(),photo_batch_.items().end(),
                [](const auto& item){return item.mark_presented;}),
            "actual complete captured batch lacks a marked presentation, Source score or exact assessment disposition");
        observe_apple_reports();
        if(e_.resume_river)require(e_.river_source_score>0 && (e_.river_report_stages&7u)==7u,
            "strict River requires positive selected/assessed/published actual objective");
        if(e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution)
            require(std::all_of(e_.apple_source_scores.begin(),e_.apple_source_scores.end(),
                [](std::int32_t score){return score>0;}) &&
                std::all_of(e_.apple_report_stages.begin(),e_.apple_report_stages.end(),
                    [](unsigned stages){return (stages&7u)==7u;}),
                "native2-apple requires actual Camera-positive5/6 exact selected/assessed/published canonical Reports");
        if(e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs)
            require(e_.lapras_source_score>0 && (e_.lapras_report_stages&7u)==7u,
                "campaign-lapras requires exact selected/assessed/published positive late131 Report");
        require(p.marked>0 && p.scored>0 && (e_.mode!=Mode::course || p.report_before==0) &&
            p.intro_presented && p.intro_ack_requested && p.intro_ack_consumed && p.retired_element_seen &&
            p.report_after>=p.report_before && p.score_after>=p.score_before &&
            p.filter_seen && p.filter_unwound && p.menu_reset && p.menu_refreshed && p.confirmation_seen &&
            p.selected_identity && p.assessment_identity && p.assessment_progress>=2 && p.summary_seen &&
            p.save_ack_requested && p.save_ack_consumed && p.save_ack_released &&
            p.final_ack_serial>p.save_ack_serial && p.capture_frame[0]>p.frame_floor[0] &&
            p.capture_frame[3]>p.frame_floor[3] && p.results[1]==13 &&
            p.returned && p.oak_presented && p.oak_frames>0 && p.oak_presentations>0 && p.oak_updates>0 &&
            std::all_of(p.joined.begin(),p.joined.end(),[](bool value){return value;}) &&
            std::all_of(p.captured.begin(),p.captured.end(),[](bool value){return value;}),
            "actual same-trip Camera selection/assessment/Report identity/rendered returned Oak/join proof incomplete");
        for(std::size_t i=0;i<2;++i)
            require(p.updates[i]>0 && p.frames[i]>0 && p.presentations[i]>0 && p.retirements[i]==1,
                "actual post-course owner lacked updates/render/presentation/retirement");
        std::ofstream batch(proof_root_/"course-photo-batch.tsv");
        batch<<"course_epoch\troll\tspecies\tSource_score\tReport_slot\tnormalized_digest\tmarked_revision\tselected_revision\tmarked\tpresented\tselected\treported\tassessed\tretained\tplanned_disposition\tprior_saved_score\tdefault_OLD_Source_consumed_A\n";
        for(const auto& item:photo_batch_.items())
            batch<<photo_batch_.epoch()<<'\t'<<item.planned.record.index<<'\t'<<item.planned.species<<'\t'
                <<item.planned.score<<'\t'<<item.planned.report_index<<'\t'<<item.captured_digest<<'\t'
                <<item.marked_revision<<'\t'<<item.selected_revision<<'\t'<<item.marked<<'\t'<<item.mark_presented
                <<'\t'<<item.selected<<'\t'<<item.reported<<'\t'<<item.assessed<<'\t'<<item.retained
                <<'\t'<<(item.planned.disposition==isle::private_campaign::PhotoDisposition::retain_existing_report?
                    "retain_existing_report":"publish_new_report")
                <<'\t'<<item.prior_report_score<<'\t'<<item.old_report_confirmed_a<<'\n';
        batch.close();require(bool(batch),"actual complete captured-batch ledger could not be retained");
        post_log_.flush();
        require(bool(post_log_),"actual post-course source ledger write failed");
    }
    void validate_saved_continuation() const {
        const auto& p=e_.post;
        require(p.oak_saved && p.committed && p.save_generation>p.save_generation_before &&
            p.committed.generation()==p.save_generation && p.oak_exit_observed &&
            p.title_serial>p.oak_serial && p.title_updates>0 && p.title_frames>0 &&
            p.title_presentations>0 && p.title_presented && p.title_state==2 &&
            (p.credits_serial?(p.oak_result==static_cast<std::int32_t>(p.credits_argument) && p.credits_joined && p.credits_result==8 &&
                p.credits_updates>0 && p.credits_frames>0 && p.credits_presentations>0 && p.credits_visible):p.oak_result==8),
            "actual Oak acknowledged save/Original continuation/presented Title8 proof incomplete");
        if(e_.resume_river)require(e_.requested_course==3 && e_.initial_oak_result==3 &&
            e_.river_objective!=isle::private_campaign::RiverPhotoObjective::none &&
            e_.river_report_stages==15 && e_.river_source_score>0 &&
            e_.river_gear_flags[0]==1 && e_.river_gear_flags[1]==1,
            "River continuation lacks legal one-ride objective acknowledged identity and Apple-only boundaries");
        if(e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution)
            require(e_.requested_course==2 && e_.authored_course_profile &&
                std::all_of(e_.apple_gear_flags.begin(),e_.apple_gear_flags.begin()+4,
                    [](int flags){return flags==1;}) &&
                std::all_of(e_.apple_report_stages.begin(),e_.apple_report_stages.end(),
                    [](unsigned stages){return stages==15;}),
                "native2-apple lacks authored Apple-only entry/retirement/Oak/Save boundaries or exact saved5/6 Reports");
        if(e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs)
            require(e_.campaign_first_unlock && e_.requested_course==0 && e_.unseeded_profile &&
                !e_.authored_course_profile && e_.lapras_entry_gear==0 && e_.lapras_source_score>0 &&
                e_.lapras_report_stages==15,
                "campaign-lapras lacks unseeded no-item entry or acknowledged exact positive late131 Report");
    }
    void validate_first_unlock() {
        const auto& p=e_.post;
        const auto unlocked=p.committed.unlocked_course();
        const auto known=p.committed.selected_course();
        require(e_.unseeded_profile && !e_.authored_course_profile && p.report_before==0 &&
            p.report_after>=6 && photo_batch_.count()>=6 && unlocked && unlocked.value>=1 && known &&
            known.value<=static_cast<unsigned>(unlocked.value),
            "fresh actual Source Report batch did not produce a durable natural six-species unlock");
        e_.natural_unlocked=unlocked.value;e_.natural_known=static_cast<int>(known.value);
    }
    void choose_course_photo(const IsleCameraCheckSource& camera) {
        if(photo_batch_.count())return;
        const auto count=camera.D_camera_check_80208964;
        require(count>0 && count<=ISLE_PHOTO_ROLL_CAPACITY,"actual scored Camera roll count unavailable");
        std::ofstream scores(proof_root_/"course-roll-scores.tsv");
        scores.precision(std::numeric_limits<float>::max_digits10);
        scores<<"course_epoch\troll\tspecies\tSource_score\twell_framed\tpose_points\tcompleteness\tproximity\tspecial_bonus\tsame_species_bonus"
            <<"\tprimary_raw_id\tprimary_animation\tprimary_pose_id\tprimary_special_id\tprimary_animation_time\tprimary_yaw"
            <<"\tcamera_eye_x\tcamera_eye_y\tcamera_eye_z\tcamera_at_x\tcamera_at_y\tcamera_at_z\n";
        for(int i=0;i<count;++i) {
            const auto& row=camera.D_camera_check_80249B30[static_cast<std::size_t>(i)];
            IslePhotoRecord record{};
            require(row.unk_00 && isle_application_photos_identify(camera.common.photos,row.unk_00,&record)==ISLE_GAME_OK &&
                record.storage==ISLE_PHOTO_ROLL,"actual score component row is not a captured canonical roll");
            const auto& captured=*record.photo;
            const auto& primary=captured.pokemons[0];
            scores<<course_epoch_<<'\t'<<record.index<<'\t'<<row.unk_08<<'\t'<<row.unk_04<<'\t'
                <<row.unk_0C<<'\t'<<row.unk_0E<<'\t'<<row.unk_10<<'\t'<<row.unk_12<<'\t'
                <<row.unk_14<<'\t'<<row.unk_16<<'\t'<<primary.pokemonID<<'\t'
                <<unsigned(primary.unk_00_13)<<'\t'<<unsigned(primary.poseID)<<'\t'
                <<unsigned(primary.specialID)<<'\t'<<primary.animationTime<<'\t'<<primary.yaw<<'\t'
                <<captured.unk_08.x<<'\t'<<captured.unk_08.y<<'\t'<<captured.unk_08.z<<'\t'
                <<captured.unk_14.x<<'\t'<<captured.unk_14.y<<'\t'<<captured.unk_14.z<<'\n';
        }
        scores.close();require(bool(scores),"actual Source score component ledger write failed");
        if(e_.campaign_first_unlock || continuous_campaign(e_) || e_.capture_goal==isle::private_course::CaptureGoal::sign ||
            (e_.mode==Mode::native_course && (e_.capture_goal==isle::private_course::CaptureGoal::photographs ||
                e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution))) {
            bool allow_reassessment=false;
            if(e_.full_campaign || e_.saved_input) {
                const auto saved=state_.save()->snapshot();
                require(bool(saved),"actual post-ride campaign observations unavailable");
                allow_reassessment=campaign_policy_.next(saved.value).allow_reassessment;
            }
            isle::private_campaign::SelectionPlan plan;
            if(e_.campaign_retained && e_.campaign_trips==1) {
                const auto saved=state_.save()->snapshot();
                require(bool(saved),"retained qualification second Camera has no actual saved profile");
                validate_retained_profile(saved.value);
                require(plan.build_retained_assessment(camera)==ISLE_GAME_OK && plan.count==1,
                    "actual second Beach roll has no positive non-improving ordinary saved-Report photograph");
            } else require(plan.build(camera,allow_reassessment)==ISLE_GAME_OK,
                "actual useful or retained-assessment Source photo plan could not be built");
            photo_batch_.freeze(camera,plan.photos(),course_probe_.get(),course_epoch_);
        } else {
            isle::private_campaign::PlannedPhoto chosen{};
            for(int i=0;i<count;++i) {
                const auto& row=camera.D_camera_check_80249B30[static_cast<std::size_t>(i)];
                if(!row.unk_00 || row.unk_08<=0 || row.unk_08>151 || row.unk_04<=0)continue;
                IslePhotoRecord record{};
                require(isle_application_photos_identify(camera.common.photos,row.unk_00,&record)==ISLE_GAME_OK &&
                    record.storage==ISLE_PHOTO_ROLL,"actual positive Camera row is not a canonical roll photograph");
                if(!chosen.record.photo || record.index<chosen.record.index)chosen={record,row.unk_08,row.unk_04,-1};
            }
            require(chosen.record.photo && isle_application_photos_report_index(camera.common.photos,chosen.species,
                &chosen.report_index)==ISLE_GAME_OK,"actual captured roll has no positive-score ordinary Source photograph");
            photo_batch_.freeze(camera,{&chosen,1},course_probe_.get(),course_epoch_);
        }
        require(e_.full_campaign || e_.saved_input || photo_batch_.count()>0,
            "actual campaign roll has no useful Source-admissible photograph");
        observe_apple_reports();
        if(e_.resume_river)require(e_.river_source_score>0 && e_.river_capture_digest,
            "River actual best-photo plan has no positive qualified required species; empty/no-better is not success");
        if(e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution)
            require(std::all_of(e_.apple_source_scores.begin(),e_.apple_source_scores.end(),
                [](std::int32_t score){return score>0;}),
                "native2-apple Camera has no actual positive-scored species5/6 pair; raw primary IDs are insufficient");
        if(e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs)
            require(e_.lapras_source_score>0,
                "campaign-lapras best-photo plan has no positive qualified late131 photograph");
        e_.post.batch_count=photo_batch_.count();batch_mark_=0;
        for(const auto& item:photo_batch_.items())
            std::cout<<"course_photo_batch_item epoch="<<course_epoch_<<" roll="<<item.planned.record.index
                <<" species="<<item.planned.species<<" score="<<item.planned.score
                <<" prior_saved_score="<<item.prior_report_score
                <<" disposition="<<(item.planned.disposition==isle::private_campaign::PhotoDisposition::retain_existing_report?
                    "retain_existing_report":"publish_new_report")
                <<" captured_digest="<<item.captured_digest<<'\n';
    }
    void locate_course_photo(const IsleCameraCheckSource& camera) {
        require(batch_mark_<photo_batch_.count(),"actual Camera grid has no current captured batch target");
        const auto* chosen=photo_batch_.items()[batch_mark_].planned.record.photo;
        const auto first=camera.D_camera_check_8024A1C0,count=camera.D_camera_check_8024A1C4;
        require(first>=0 && count>=0 && first<=60-count,"actual Source visible Camera grid range invalid");
        int target=-1;
        for(int i=0;i<count;++i)
            if(camera.D_camera_check_80249B30[static_cast<std::size_t>(first+i)].unk_00==chosen)target=i;
        const auto cursor=camera.D_camera_check_80208960;
        if(camera.D_camera_check_802089F0>0) {
            // Source automatically opens a filtered detail view. Unwind if it
            // is not our chosen photograph; never mark an unrelated first row.
            request_post_pulse(target>=0 && cursor==target?button_a:button_b);
            return;
        }
        if(camera.D_camera_check_802089E8<0 || camera.D_camera_check_802089EC<0)return;
        require(target>=0 && cursor>=0 && cursor<60,"actual unfiltered Source grid lost chosen photograph");
        if(cursor/6!=target/6)request_post_pulse(0,0,target>cursor?64:-64);
        else if(cursor%3!=target%3)request_post_pulse(0,0,target%3>cursor%3?64:-64);
        else if((cursor%6)/3!=(target%6)/3)request_post_pulse(0,target%6>cursor%6?-64:64);
        else request_post_pulse(button_a);
    }
    std::string post_diagnostic() const {
        const auto& p=e_.post;
        std::array<char,1536> text{};
        std::snprintf(text.data(),text.size(),
            "last_post stage=%s serial=%llu/%llu updates=%llu/%llu retrace=%llu E4/E8/EC/F0=%d/%d/%d/%d slot=%d"
            " photo_cursor=%d mark=%d/%d roll/species=%d/%d selected_roll/species=%d/%d score=%u identity=%d/%d"
            " phase/skip/progress=%d/%d/%u captures=%d%d%d%d report=%d/%lld report_slot=%d status=%d/%d"
            " requested=%u,%d published=%u,%u,%u,%d consumed=%d,%d pulse=%u summary=%llu,%dx%d,%d photo=%d,%d,attr%d",
            post_stage_name(post_stage_),static_cast<unsigned long long>(p.serial[0]),
            static_cast<unsigned long long>(p.serial[1]),static_cast<unsigned long long>(p.updates[0]),
            static_cast<unsigned long long>(p.updates[1]),static_cast<unsigned long long>(p.last_retrace),
            p.camera_e4,p.camera_e8,p.camera_ec,p.camera_f0,p.slot,p.photo_cursor,p.marked,p.live_marked,
            p.marked_roll,p.marked_species,p.selected_roll,p.selected_species,p.selected_score,
            int(p.selected_identity),int(p.report_identity),p.phase,p.skip,p.assessment_progress,
            int(p.captured[0]),int(p.captured[1]),int(p.captured[2]),int(p.captured[3]),
            p.report_after,static_cast<long long>(p.score_after),p.report_slot,p.scene_status,p.source_status,
            unsigned(p.requested_buttons),int(p.requested_y),unsigned(p.published_buttons),unsigned(p.published_pad),
            unsigned(p.published_released),int(p.published_y),p.source_current,p.source_pressed,p.pulse,
            static_cast<unsigned long long>(p.summary_serial),p.summary_width,p.summary_height,int(p.summary_visible),
            p.photo_x,p.photo_y,p.photo_attr);
        return text.data();
    }
    static bool on_screen(const IsleSprite& sprite) noexcept {
        return !(sprite.attr&ISLE_SP_HIDDEN) && sprite.alpha && sprite.scalex>0 && sprite.scaley>0 &&
            sprite.x<320 && sprite.y<240 &&
            sprite.x+sprite.width*sprite.scalex>0 && sprite.y+sprite.height*sprite.scaley>0;
    }
    static bool visible_photo(const IsleSprite& sprite) noexcept {
        if(!on_screen(sprite))return false;
        const float width=sprite.width*sprite.scalex,height=sprite.height*sprite.scaley;
        const float left=std::max(0.0f,static_cast<float>(sprite.x));
        const float top=std::max(0.0f,static_cast<float>(sprite.y));
        const float right=std::min(320.0f,sprite.x+width),bottom=std::min(240.0f,sprite.y+height);
        // Comparison layouts intentionally clip an edge. Require a meaningful
        // image area, not a one-pixel slide-in or a particular evaluation phase.
        return width>0 && height>0 && (right-left)*(bottom-top)>=width*height*.5f;
    }
    static const IsleSprite* sprite_view(IslePostCourseWindow* window,IsleGameSprite* sprite) {
        if (!sprite) return nullptr;
        const IsleSprite* view=nullptr;
        const auto result=isle::post_course::Window::observe_sprite(window,sprite,&view);
        if (result==ISLE_GAME_INVALID_ARGUMENT) return nullptr;
        require(result==ISLE_GAME_OK,"actual post-course attached sprite observation failed");
        return view;
    }
    template<class Element>
    static const IsleSprite* element_view(IslePostCourseWindow* window,const Element* element) {
        if (!element) return nullptr;
        const IsleSprite* view=nullptr;
        require(isle::post_course::Window::observe_element(window,element->handle,&view)==ISLE_GAME_OK,
            "actual post-course element observation failed");
        return view;
    }
    static bool acknowledgment_ready(const IslePostCourseSceneSource& source,
            IslePostCourseElement element,int line) {
        const auto& ack=source.acknowledgment;
        isle::post_course::WindowObservation observation{};
        require(isle::post_course::Window::observe_operations(source.window,&observation)==ISLE_GAME_OK,
            "actual post-course operation observation failed");
        // The helper has actually read neutral input and is suspended inside
        // its poll loop, not its initial wait or its post-consumption wait.
        return ack.active && ack.waiting && ack.polls && ack.caller_line==line &&
            ack.element.owner==element.owner && ack.element.serial==element.serial &&
            !ack.current_buttons && !ack.pressed_buttons &&
            !observation.printing && !observation.skip_enabled &&
            !observation.prints && !observation.fades && !observation.layouts;
    }
    void observe_capture_readiness(std::size_t capture,std::size_t source) {
        auto& p=e_.post;
        if (p.ready_update[capture]) return;
        p.ready_update[capture]=p.updates[source];
        p.ready_retrace[capture]=timeline_.progress.ordinal();
        const auto view=application_.view();
        if (view.post && (capture==0 || capture==3)) {
            const auto& ack=view.post->source().acknowledgment;
            p.ready_ack_serial[capture]=ack.serial;p.ready_ack_line[capture]=ack.caller_line;
            p.ready_ack_polls[capture]=ack.polls;
        }
    }
    void sample_post_input() {
        auto& p=e_.post;
        const auto& snapshot=input_.snapshot();
        p.requested_buttons=controller_.buttons;p.requested_y=controller_.stick_y;
        p.published_buttons=snapshot.ports[0].buttons;p.published_y=snapshot.ports[0].stick_y;
        p.published_pad=snapshot.primary().buttons;p.published_released=snapshot.primary().released;
        p.pulse=static_cast<unsigned>(post_pulse_);p.stage=static_cast<int>(post_stage_);
        p.last_retrace=timeline_.progress.ordinal();
    }
    bool release_post_pulse() {
        const auto& sample=input_.snapshot();
        const auto& published=sample.ports[0];
        const auto& pad=sample.primary();
        const bool neutral=published.error==0 && !published.buttons && !published.stick_x && !published.stick_y &&
            !pad.buttons && !pad.stick_x && !pad.stick_y;
        if (post_pulse_==PostPulse::pressed) {
            if (published.error || published.buttons!=controller_.buttons ||
                published.stick_x!=controller_.stick_x || published.stick_y!=controller_.stick_y ||
                pad.buttons!=controller_.buttons || pad.stick_x!=controller_.stick_x || pad.stick_y!=controller_.stick_y)
                return false;
            controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
            post_pulse_=PostPulse::releasing;
            return false;
        }
        controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
        if (post_pulse_==PostPulse::releasing) {
            if (neutral) post_pulse_=PostPulse::ready;
            // Retain an entire observed Source update at the real release.
            return false;
        }
        return neutral;
    }
    void request_post_pulse(std::uint16_t buttons,std::int8_t y=0,std::int8_t x=0) {
        controller_.buttons=buttons;controller_.stick_x=x;controller_.stick_y=y;post_pulse_=PostPulse::pressed;
    }
    void hold_post_input() {
        controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
        if (post_pulse_==PostPulse::pressed) post_pulse_=PostPulse::releasing;
    }
    void write_post_row(const char* kind,std::uint64_t serial,std::uint64_t update) {
        auto& p=e_.post;
        sample_post_input();
        require(p.rows<20000,"bounded post-course observation ledger exhausted");
        std::array<char,512> row{};
        std::size_t used=std::char_traits<char>::length(kind);
        require(used<row.size(),"bounded post-course row kind overflow");
        std::copy_n(kind,used,row.data());
        const auto field=[&](auto value) {
            require(used+1<row.size(),"bounded post-course observation row exhausted");
            row[used++]='\t';
            const auto written=std::to_chars(row.data()+used,row.data()+row.size()-1,value);
            require(written.ec==std::errc{},"bounded post-course observation field exhausted");
            used=static_cast<std::size_t>(written.ptr-row.data());
        };
        field(serial);field(update);field(p.last_retrace);field(p.stage);
        field(p.camera_e4);field(p.camera_e8);field(p.camera_ec);field(p.camera_f0);field(p.slot);
        field(p.photo_cursor);field(p.marked);field(p.live_marked);field(p.marked_roll);field(p.marked_species);
        field(p.selected_roll);field(p.selected_species);field(p.selected_revision);field(p.scored);
        field(p.selected_score);field(p.phase);field(p.skip);
        field(p.assessment_progress);
        field(unsigned(p.captured[0])|unsigned(p.captured[1])<<1|unsigned(p.captured[2])<<2|unsigned(p.captured[3])<<3);
        field(p.report_after);field(p.score_after);field(p.report_slot);field(unsigned(p.selected_identity)|unsigned(p.report_identity)<<1);
        field(p.scene_status);field(p.source_status);field(p.requested_buttons);field(int(p.requested_y));
        field(p.published_buttons);field(p.published_pad);field(p.published_released);field(int(p.published_y));
        field(p.source_current);field(p.source_pressed);field(p.pulse);field(p.summary_serial);
        field(p.summary_width);field(p.summary_height);field(int(p.summary_visible));
        field(p.photo_x);field(p.photo_y);field(p.photo_attr);
        field(unsigned(p.intro_prompt_seen)|unsigned(p.intro_presented)<<1|unsigned(p.intro_ack_requested)<<2|
            unsigned(p.intro_ack_consumed)<<3|unsigned(p.retired_element_seen)<<4);
        row[used++]='\n';
        post_log_.write(row.data(),static_cast<std::streamsize>(used));
        ++p.rows;require(bool(post_log_),"bounded post-course observation ledger failed");
    }
    void observe_photo_identity(const IslePhotoCheckSource& photo) {
        auto& p=e_.post;
        photo_batch_.observe_selected(photo);
        photo_batch_.observe_reports();
        if(e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution &&
            (p.batch_selected!=photo_batch_.selected_count() || p.batch_reported!=photo_batch_.reported_count() ||
                p.batch_assessed!=photo_batch_.assessed_count()))observe_apple_reports();
        p.batch_selected=photo_batch_.selected_count();p.batch_reported=photo_batch_.reported_count();
        p.batch_assessed=photo_batch_.assessed_count();p.batch_retained=photo_batch_.retained_count();
        p.scored=static_cast<int>(p.batch_selected);
        p.selected_identity=p.batch_selected==photo_batch_.count();
        p.report_identity=p.batch_reported==photo_batch_.count();
        p.assessment_identity=p.batch_assessed==photo_batch_.count();
        const auto& first=photo_batch_.items().front();
        if(first.selected) {
            p.selected_roll=first.planned.record.index;p.selected_revision=first.selected_revision;
            p.selected_species=first.planned.species;p.selected_score=static_cast<std::uint32_t>(first.planned.score);
            p.selected_digest=first.captured_digest;
        }
        if(first.assessed) {p.report_slot=first.planned.report_index;p.report_digest=first.report_digest;}
        p.retained_old_confirmed_a=first.old_report_confirmed_a;
    }
    void observe_photo_display(const IslePhotoCheckSource& photo) {
        auto& p=e_.post;
        p.phase=photo.D_801F3E30_9A38A0;p.skip=photo.D_801F3E34_9A38A4;
        p.source_current=static_cast<int>(photo.input.currentButtons);
        p.source_pressed=static_cast<int>(photo.input.pressedButtons);
        require(p.skip==0,"original assessment was skipped instead of driven through dialogue");
        if (p.phase>=0 && p.phase<32) p.assessment_mask|=1u<<p.phase;
        const auto* element=element_view(photo.common.window,photo.D_802290E0_9D8B50);
        p.retired_element_seen|=photo.D_802290E0_9D8B50 && photo.D_802290E0_9D8B50->handle.serial && !element;
        if (element && element->width==204 && element->height==120)
            p.initial_element_serial=photo.D_802290E0_9D8B50->handle.serial;
        p.summary_width=element?element->width:0;p.summary_height=element?element->height:0;
        const bool summary=element && element->width==216 && element->height==72 &&
            p.initial_element_serial && photo.D_802290E0_9D8B50->handle.serial>p.initial_element_serial && on_screen(*element);
        if (summary) p.summary_serial=photo.D_802290E0_9D8B50->handle.serial;
        p.summary_visible=summary;p.summary_seen|=summary;
        const auto& pair=photo.D_802290A0_9D8B10[0];
        const IsleSprite* displayed=nullptr;
        if (pair.gobj) {
            const auto result=isle::post_course::Window::observe_sprite_root(photo.common.window,pair.gobj,&displayed);
            require(result==ISLE_GAME_OK || result==ISLE_GAME_INVALID_ARGUMENT,
                "actual selected-photo sprite root observation failed");
        }
        const auto* image=sprite_view(photo.common.window,pair.sobj);
        p.photo_x=displayed?displayed->x:0;p.photo_y=displayed?displayed->y:0;p.photo_attr=displayed?displayed->attr:-1;
        // Original1862 replays the actual selected capture into pair0's child.
        // Observe its real bitmap and moving parent, not an incidental phase:
        // low-value/improvement-only batches can legitimately skip phase0.
        assessment_visible_=p.selected_identity && displayed && visible_photo(*displayed) &&
            image && !(image->attr&ISLE_SP_HIDDEN) && image->alpha && image->bitmap && image->bitmap->buf;
        if (assessment_visible_ && p.assessment_progress==0) {
            p.assessment_progress=1;
            post_stage_=PostStage::assessment_hold;
        }
        const auto& ack=photo.common.acknowledgment;
        if (p.save_ack_requested && ack.consumed_serial==p.save_ack_serial &&
            (ack.consumed_buttons&button_a)) p.save_ack_consumed=true;
        if (p.save_ack_consumed && post_pulse_==PostPulse::ready &&
            !p.published_buttons && !p.published_pad) p.save_ack_released=true;
        const bool final_wait=photo.D_802290DC_9D8B4C &&
            acknowledgment_ready(photo.common,photo.D_802290DC_9D8B4C->handle,2302);
        summary_ready_=summary && p.assessment_progress>=2 && p.assessment_identity &&
            p.report_after>=p.report_before && p.score_after>=p.score_before &&
            p.save_ack_consumed && p.save_ack_released && final_wait && ack.serial>p.save_ack_serial;
        if (summary_ready_) {
            p.final_ack_serial=ack.serial;observe_capture_readiness(3,1);
            if (!p.captured[3]) post_stage_=PostStage::summary_hold;
        }
        if ((post_stage_==PostStage::assessment_hold && !p.captured[2]) ||
            (summary && !p.captured[3] && !(p.save_ack_requested && post_pulse_==PostPulse::pressed)))
            hold_post_input();
    }
    void drive_post(const isle::post_course::Scene& post) {
        auto& p=e_.post;
        const auto* camera=post.camera_source();
        const auto* photo=post.photo_source();
        const auto i=camera?0u:1u;
        ++p.updates[i];p.scene_status=static_cast<int>(post.status());p.source_status=post.source().status;
        sample_post_input();
        require(post.error()==ISLE_GAME_OK && post.source().status==ISLE_GAME_OK,post.message());
        const bool ready=release_post_pulse();
        if (camera) {
            p.camera_e4=camera->D_camera_check_802089E4;p.camera_e8=camera->D_camera_check_802089E8;
            p.camera_ec=camera->D_camera_check_802089EC;p.camera_f0=camera->D_camera_check_802089F0;
            p.photo_cursor=camera->D_camera_check_80208960;p.slot=-1;p.source_current=p.source_pressed=-1;
            if (const auto* consumed=post.camera_input_observation(0)) {
                p.source_current=static_cast<int>(consumed->currentButtons);p.source_pressed=static_cast<int>(consumed->pressedButtons);
                const auto& ack=camera->common.acknowledgment;
                p.intro_ack_consumed|=p.intro_ack_requested && ack.consumed_serial==p.intro_ack_serial &&
                    (ack.consumed_buttons&button_a);
            }
            const auto* dialogue=element_view(camera->common.window,camera->D_camera_check_80249914);
            const bool intro_visible=dialogue && on_screen(*dialogue);
            intro_ready_=p.camera_e4<0 && intro_visible && camera->D_camera_check_80249914 &&
                acknowledgment_ready(camera->common,camera->D_camera_check_80249914->handle,1039);
            if (intro_ready_) {
                p.intro_prompt_seen=true;p.intro_ack_serial=camera->common.acknowledgment.serial;
                observe_capture_readiness(0,0);
            }
            if (p.camera_e4>=0)
                require(isle::post_course::Window::observe_layout_slot_id(camera->common.window,static_cast<std::size_t>(p.camera_e4),
                    &p.slot)==ISLE_GAME_OK,"actual Camera menu slot unavailable");
            p.live_marked=photo_batch_.epoch()?photo_batch_.observe_marks(*camera):0;
            p.batch_marked=photo_batch_.marked_count();p.marked=static_cast<int>(p.batch_marked);
            const bool current_marked=photo_batch_.count() && photo_batch_.items()[batch_mark_].marked;
            if(photo_batch_.count() && photo_batch_.items().front().marked && p.marked_roll<0) {
                const auto& first=photo_batch_.items().front();
                p.marked_roll=first.planned.record.index;p.marked_revision=first.marked_revision;
                p.marked_species=first.planned.species;p.marked_digest=first.captured_digest;
            }
            p.filter_seen|=current_marked && p.camera_f0>0;
            p.filter_unwound|=current_marked && p.filter_seen && p.camera_f0==0;
            if(current_marked && (post_stage_==PostStage::choose || post_stage_==PostStage::locate_photo))
                post_stage_=PostStage::marked_presentation;
            if(post_stage_==PostStage::marked_presentation && p.captured[1] &&
                photo_batch_.items()[batch_mark_].mark_presented)post_stage_=PostStage::filter_unwind;
            if(post_stage_==PostStage::filter_unwind && p.camera_f0==0)post_stage_=PostStage::outer_grid;
            if(post_stage_==PostStage::outer_grid && p.camera_e4==-1) {
                p.menu_reset=true;post_stage_=PostStage::menu_refresh;
            }
            if(post_stage_==PostStage::menu_refresh && p.camera_e4>=0) {
                p.menu_refreshed=true;
                if(batch_mark_+1<photo_batch_.count()) {++batch_mark_;post_stage_=PostStage::choose;}
                else post_stage_=PostStage::select_oak;
            }
            if (post_stage_==PostStage::await_confirmation && p.camera_f0>0) {
                p.confirmation_seen=true;post_stage_=PostStage::confirm;
            }
            if (post_stage_==PostStage::marked_presentation || post_stage_==PostStage::filter_unwind)
                hold_post_input();
            // df8815e 87D1A0: successful mark owns its wait/unwind. E4 is
            // cached throughout the nested grid: only the later -1 reset and
            // refreshed live slot authorize down; F0 then proves confirmation.
            if (ready) {
                // Optional original intro acknowledgments precede final1039.
                // Only that final completed wait must hold for its capture.
                const auto& ack=camera->common.acknowledgment;
                const bool earlier_intro=camera->D_camera_check_80249914 && p.camera_e4<0 &&
                    (ack.caller_line==1025 || ack.caller_line==1031) &&
                    acknowledgment_ready(camera->common,camera->D_camera_check_80249914->handle,ack.caller_line);
                if (post_stage_==PostStage::choose && (earlier_intro ||
                    (p.captured[0] && (p.camera_e4>=0 || (intro_ready_ && p.intro_presented))))) {
                    if (p.camera_e4<0 && !earlier_intro) p.intro_ack_requested=true;
                    if(p.camera_e4>=0) {
                        choose_course_photo(*camera);
                        post_stage_=photo_batch_.count()?PostStage::locate_photo:PostStage::select_oak;
                        if(photo_batch_.count())request_post_pulse(button_a);
                    } else request_post_pulse(button_a);
                }
                else if (post_stage_==PostStage::locate_photo) locate_course_photo(*camera);
                else if (post_stage_==PostStage::outer_grid) request_post_pulse(button_b);
                else if (post_stage_==PostStage::select_oak) {
                    require(p.live_marked==static_cast<int>(photo_batch_.count()),
                        "actual Camera would submit an incomplete live marked batch");
                    if (p.slot!=22) request_post_pulse(0,-64);
                    else {request_post_pulse(button_a);post_stage_=PostStage::await_confirmation;}
                } else if (post_stage_==PostStage::await_confirmation || post_stage_==PostStage::confirm)
                    request_post_pulse(button_a);
            }
        } else {
            require(photo,"actual post-course owner has no typed Source context");
            observe_photo_identity(*photo);read_report(p.report_after,p.score_after);observe_photo_display(*photo);
            if (post_stage_==PostStage::assessment_hold && p.captured[2]) post_stage_=PostStage::assess;
            if (post_stage_==PostStage::summary_hold && p.captured[3]) post_stage_=PostStage::photo_finish;
            const auto* dialogue=element_view(photo->common.window,photo->D_802290DC_9D8B4C);
            const auto& ack=photo->common.acknowledgment;
            const bool save_wait=p.summary_visible && photo->D_802290DC_9D8B4C &&
                acknowledgment_ready(photo->common,photo->D_802290DC_9D8B4C->handle,2197);
            if (ready && save_wait && !p.save_ack_requested) {
                p.save_ack_serial=ack.serial;p.save_ack_requested=true;request_post_pulse(button_a);
            } else if (ready && dialogue && on_screen(*dialogue) &&
                ((!p.summary_visible && (post_stage_==PostStage::photo_intro || post_stage_==PostStage::assess)) ||
                 (post_stage_==PostStage::photo_finish && summary_ready_ && p.captured[3])))
                request_post_pulse(button_a);
        }
        write_post_row(camera?"CameraCheck9":"PhotoCheck15",p.serial[i],p.updates[i]);
    }
    void drive_returned_oak(const isle::oaks_lab::Scene& oak) {
        using Phase=isle::oaks_lab::Phase;
        auto& p=e_.post;
        ++p.oak_updates;
        const auto view=oak.view();
        require(!oak.failed(),oak.error());
        if(p.oak_phase!=int(view.phase) || p.oak_slot!=view.selected_slot) {
            p.oak_phase=int(view.phase);p.oak_slot=view.selected_slot;
            std::cout<<"returned_oak_source phase="<<p.oak_phase<<" slot="<<p.oak_slot
                <<" page="<<view.page_address<<" commit_attempts="<<view.commit_attempts<<std::endl;
        }
        if(continuous_campaign(e_) && campaign_stage_==CampaignStage::resume_oak) {
            if(view.exit_requested) {
                require(view.phase==Phase::complete && view.source_result==e_.requested_course,
                    "resumed campaign Oak did not select its real next course");
                p.oak_result=view.source_result;p.oak_exit_observed=true;hold_post_input();
            } else if(p.oak_presented && release_post_pulse())drive_oak(oak);
            return;
        }
        if(view.commit_attempts && isle::oaks_lab::commit_acknowledged(view.commit) && !p.oak_saved) {
            auto saved=state_.save()->snapshot();
            require(saved && saved.value.generation()==view.commit.generation &&
                view.commit.generation>p.save_generation_before,
                "actual Oak save did not publish a new acknowledged canonical generation");
            observe_apple_gear(e_,saved.value,3);
            validate_apple_saved_reports(saved.value);
            if(p.natural_empty) {
                validate_empty_reports(saved.value);
                read_report(p.report_after,p.score_after);
                require(p.report_after==p.report_before && p.score_after==p.score_before,
                    "natural empty acknowledged Save changed Report totals");
                p.empty_reports_unchanged=true;
            }
            p.committed=std::move(saved.value);p.save_generation=view.commit.generation;p.oak_saved=true;
        }
        if(view.exit_requested) {
            if(continuous_campaign(e_))freeze_campaign_trip();
            require(view.phase==Phase::complete && p.oak_saved &&
                (view.source_result==8 || (view.source_result>=17 && view.source_result<=19) ||
                    (continuous_campaign(e_) && campaign_next_prepared_ && view.source_result==e_.requested_course)),
                "actual returned Oak exited without its acknowledged save or legitimate Source continuation");
            p.oak_result=view.source_result;p.oak_exit_observed=true;hold_post_input();return;
        }
        require(view.phase!=Phase::save_failed,"actual returned Oak save failed");
        const bool ready=release_post_pulse();
        if(!p.oak_presented || e_.returned_oak_cancel) {hold_post_input();return;}
        if(!ready)return;
        if(continuous_campaign(e_) && p.oak_saved && view.phase==Phase::lab &&
            !campaign_route_finished() && !campaign_next_prepared_) {
            prepare_campaign_trip();campaign_stage_=CampaignStage::select_course;
        }
        if(continuous_campaign(e_) && campaign_next_prepared_) {drive_oak(oak);return;}
        if(view.phase==Phase::page_wait)request_post_pulse(button_a);
        else if(view.phase==Phase::repeat_question || view.phase==Phase::courses || view.phase==Phase::confirmation)
            request_post_pulse(button_b);
        else if(view.phase==Phase::lab) {
            // Original main layout slot7 is Save buttonID4, NOT Manager scene4.
            if(view.selected_slot!=7)request_post_pulse(0,-64);
            else request_post_pulse(button_a);
        } else if(view.phase==Phase::save_prompt)request_post_pulse(button_a);
        else if(view.phase==Phase::keep_going) {
            require(p.oak_saved,"Source keep-going prompt preceded acknowledged save");
            if(continuous_campaign(e_))freeze_campaign_trip();
            request_post_pulse(continuous_campaign(e_) && !campaign_route_finished()?button_a:button_b);
        } else if(view.page_address==0x801c6a94 && view.printed_characters && !p.oak_saved) {
            // Exact Original forced-save second line, printed with zero delay
            // before its actual A/B poll; Mew then selects Credits18 naturally.
            request_post_pulse(button_a);
        }
    }
    std::uint64_t logged_course_update_=0;
    int logged_course_status_=-1;
    std::optional<IsleGameVec3> last_position_;
    void read_report(int& count,std::int64_t& score) {
        const auto* save=state_.save();
        require(save!=nullptr,"actual post-course profile unavailable");
        count=0;score=0;
        for (std::size_t i=0;i<isle::save::game_report_count;++i) {
            const auto photo=save->photo(isle::save::PhotoSet::report,i);
            const auto points=save->report_score(i);
            require(bool(photo) && bool(points) && photo.value.size()==isle::save::game_photo_bytes,
                "actual report read failed");
            // Same canonical empty-slot word as GameSnapshot::photo_present.
            // Borrow only: no session sealing, allocation or image copy.
            const auto empty=std::all_of(photo.value.begin()+4,photo.value.begin()+8,
                [](std::byte b){return b==std::byte{0xff};});
            count+=empty?0:1;score+=points.value;
        }
    }
    void observe_course() {
        const auto view=application_.view();
        if (!view.beach) return;
        const auto status=view.beach->status();
        if (logged_course_update_==e_.updates[4] && logged_course_status_==int(status)) return;
        logged_course_update_=e_.updates[4];logged_course_status_=int(status);
        auto& c=e_.course;
        const auto& source=view.beach->source();
        require(source.status==ISLE_GAME_OK && view.beach->error()==ISLE_GAME_OK,view.beach->message());
        c.intro_seen|=source.D_beach_802CC0E4!=nullptr && source.D_beach_802CC0E0==0;
        int ending_sound=-1,outro_cart_present=0,outro_terminal=0;
        if (const auto* ending=view.beach->ending_source()) {
            const auto request=ending->D_beach_802CD9D0;
            ending_sound=request.serial?request.slot:-1;
            outro_cart_present=ending->D_beach_80347658!=nullptr;outro_terminal=ending->D_beach_802CD9D4;
            if (ending->D_beach_80347658) {
                c.outro_seen=true;
                c.ending_sound_seen|=ending_sound>=0;
                c.ending_cart_wait_seen|=ending->D_beach_802CD9D4==0;
                c.ending_cart_terminal_seen|=c.ending_cart_wait_seen && ending->D_beach_802CD9D4==1;
            }
        }
        if (status==isle::beach::LifecycleStatus::retiring) {
            c.retiring_seen=true;++c.phases[4];
        }
        const auto* player=source.player;
        course_log_ << e_.updates[4] << '\t' << timeline_.progress.ordinal() << '\t' << int(status) << '\t' << int(source.running)
            << '\t' << int(source.scene_completion_ready) << '\t' << source.D_beach_802CC018 << '\t' << source.D_beach_802CC0E0;
        if (player) {
            require(player->status==ISLE_GAME_OK && player->photo && player->photo->status==ISLE_GAME_OK,
                "actual course Root/application Photo Source failed");
            const auto& photo=*player->photo;
            c.photos=photo.gPhotoCount;c.qualifying_photos=photo.D_800AE27C;
            c.last_direction=player->gDirectionIndex;c.last_zoom_target=player->TargetDirectionZoomedIn;
            c.last_cooldown=player->sTimerAfterPhotoTaken;c.last_input_disabled=player->IsInputDisabled;
            c.last_controls=player->D_80382D04_523114;c.last_source_buttons=player->input.current_buttons;
            require(c.photos>=c.qualifying_photos && c.qualifying_photos>=0 && c.photos<=60,
                "actual native Photo roll/qualifying counters are inconsistent");
            c.intro_finished|=source.D_beach_802CC0E0==1 && player->D_80382D04_523114!=0;
            c.tutorial_seen|=player->IsTutorialEnabled!=0;
            c.tutorial_input_released|=c.qualifying_photos>=3 && !player->IsInputDisabled;
            const auto& position=player->movement.position;
            if (last_position_ && (last_position_->x!=position.x || last_position_->y!=position.y || last_position_->z!=position.z))
                ++c.movement_changes;
            last_position_=position;
            if (player->input.stick_x!=0 || player->input.stick_y!=0) ++c.stick_updates;
            const auto* ui=player->ui;
            const bool followup_message=tutorial_followup_message(ui);
            if (c.tutorial_input_released && followup_message) c.tutorial_followup_seen=true;
            c.tutorial_followup_cleared|=c.tutorial_followup_seen && !followup_message;
            c.tutorial_stick_after_message|=c.tutorial_followup_cleared &&
                (player->input.stick_x>=6 || player->input.stick_x<=-6 || player->input.stick_y>=6 || player->input.stick_y<=-6);
            if (status!=isle::beach::LifecycleStatus::retiring)
                ++c.phases[c.outro_seen?3:!c.intro_finished?0:
                    (!c.tutorial_input_released || followup_message)?1:2];
            course_log_ << '\t' << player->IsInputDisabled << '\t' << int(player->IsTutorialEnabled)
                << '\t' << int(player->D_803AE516_54E926) << '\t' << player->gDirectionIndex
                << '\t' << player->TargetDirectionZoomedIn << '\t' << player->sTimerAfterPhotoTaken
                << '\t' << photo.gPhotoCount << '\t' << photo.D_800AE27C
                << '\t' << player->movement.move_time << '\t' << player->movement.move_speed
                << '\t' << position.x << '\t' << position.y << '\t' << position.z << '\t' << player->ProgressFlags
                << '\t' << (ui?ui->Msg_IsPrinted:0) << '\t' << (ui?ui->Msg_IsInteractive:0)
                << '\t' << player->input.current_buttons << '\t' << player->input.pressed_buttons
                << '\t' << player->input.stick_x << '\t' << player->input.stick_y;
        } else course_log_ << "\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA";
        course_log_ << '\t' << ending_sound << '\t' << outro_cart_present << '\t' << outro_terminal
            << '\t' << controller_.buttons << '\t' << int(controller_.stick_x) << '\t' << int(controller_.stick_y) << '\n';
        ++c.source_rows;
        require(bool(course_log_),"actual course Source observation ledger failed");
    }
    static bool tutorial_message_displayed(const IslePlayerUiSource* ui) noexcept {
        if (!ui || ui->Msg_MessageLength<=0 ||
            static_cast<std::size_t>(ui->Msg_MessageLength)>=sizeof(ui->Msg_PrintedText)) return false;
        const auto length=static_cast<std::size_t>(ui->Msg_MessageLength);
        // Original msg.c329-375: zero-delay tutorials copy complete display
        // bytes without setting the delayed printer's Msg_IsPrinted flag.
        if (ui->Msg_PrintDelay!=0 || ui->Msg_MessageText[length]!=0 || ui->Msg_PrintedText[length]!=0 ||
            !std::equal(ui->Msg_MessageText,ui->Msg_MessageText+length,ui->Msg_PrintedText)) return false;
        const std::string_view message(reinterpret_cast<const char*>(ui->Msg_MessageText),length);
        return message=="Press \\z to aim." || message=="Press \\a to shoot." ||
            message.starts_with("Try to take a lot of Pok") || message=="Please use the Control Stick.";
    }
    static bool tutorial_followup_message(const IslePlayerUiSource* ui) noexcept {
        if (!tutorial_message_displayed(ui)) return false;
        // Verified original player.c:1875–1879. Prefix avoids depending on the
        // native font encoding of the one non-ASCII character in "Pokemon".
        constexpr std::string_view pictures="Try to take a lot of Pok",stick="Please use the Control Stick.";
        return std::equal(pictures.begin(),pictures.end(),ui->Msg_MessageText) ||
            std::equal(stick.begin(),stick.end(),ui->Msg_MessageText);
    }
    void drive_course(const IslePlayerSource& player) {
        const auto view=application_.view();
        require(view.beach && player.photo,"course controller lost its actual source observation");
        const auto prior=controller_.buttons;
        controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
        // A/Start can skip the original intro. Keep the pad released through
        // its actual animation terminal and original show-controls readiness.
        const auto& beach=view.beach->source();
        auto& evidence=e_.course;
        ++evidence.drive_calls;
        if (view.beach->status()!=isle::beach::LifecycleStatus::running) {++evidence.gate_running;return;}
        if (beach.D_beach_802CC0E0!=1) {++evidence.gate_intro;return;}
        if (!player.D_80382D04_523114) {++evidence.gate_controls;return;}
        if (evidence.outro_seen) {++evidence.gate_outro;return;}
        if (player.IsTutorialEnabled && player.photo->D_800AE27C<3) {
            // Like a real player, observe the actual presented tutorial before
            // supplying its Z/A response. A ready Source string is not proof
            // that an asynchronous GPU/window has shown that message yet.
            if (!evidence.captured[0]) return;
            controller_.buttons=button_z;
            IslePlayerPhotoFocus focus{};
            require(isle_player_photo_published_focus(player.photo,&focus)==ISLE_GAME_OK,
                "actual course published Photo focus observation failed");
            evidence.last_focus_id=focus.pokemon_id;
            if (focus.present) ++evidence.focus_present;
            if (focus.present && focus.object && focus.pokemon_id>0 && focus.pokemon_id<=151) ++evidence.focus_subject;
            if (focus.present && focus.object && focus.pokemon_id>0 && focus.pokemon_id<=151 && (focus.flags&4u))
                ++evidence.focus_qualified;
            if (player.gDirectionIndex==-1 && player.TargetDirectionZoomedIn==0) ++evidence.zoom_ready;
            if (player.sTimerAfterPhotoTaken<0) ++evidence.shutter_ready;
            if (!(prior&button_a) && focus.present && focus.object && focus.pokemon_id>0 && focus.pokemon_id<=151 &&
                (focus.flags&4u) && player.gDirectionIndex==-1 && player.TargetDirectionZoomedIn==0 &&
                player.sTimerAfterPhotoTaken<0) {
                controller_.buttons|=button_a;++e_.course.shutter_presses;
            }
            return;
        }
        if (player.photo->gPhotoCount<4 && !player.IsInputDisabled) controller_.buttons=button_z;
        if (player.photo->gPhotoCount<4 && !player.IsInputDisabled && !(prior&button_a) &&
            player.sTimerAfterPhotoTaken<0 && player.gDirectionIndex==-1 && player.TargetDirectionZoomedIn==0) {
            controller_.buttons=button_z|button_a;++evidence.shutter_presses;return;
        }
        if (player.IsTutorialEnabled && !player.D_803AE516_54E926) {
            // IsTutorialEnabled is a course-long initialization choice, not a
            // completion flag. Original C owns its real90/600 waits and joins.
            // Supply actual raw stick8 across the native follow-up message's
            // clear/unpause boundary; no consumer update counter drives it.
            if (e_.course.tutorial_followup_seen && !e_.course.tutorial_stick_after_message)
                controller_.stick_x=8;
            if (!(prior&button_a) && tutorial_followup_message(player.ui))
                controller_.buttons=button_a;
        }
        // Otherwise leave movement to original Player/World course speed and
        // ending1001. No dash, quit, end callback or progress/movement writes.
    }
    void offer(std::uint64_t ticks) {
        if (!ticks) return;
        const auto result=timeline_.progress.offer_retraces(ticks);
        require(result==h::ClockError::none || result==h::ClockError::full,"real retrace GTL admission failed");
    }
    void record_completion(const Tick& tick) {
        require(tick.completed && tick.completion_accepted && tick.completion.error==in::Error::none && !input_.pending_read(),
            "actual owned software read completion rejected");
        require(timeline_.progress.status()==h::ProgressStatus::running,timeline_.progress.message());
        ++e_.read_completions;
        if (tick.completion.acknowledged) ++e_.publication_acknowledgements;
    }
    void complete_read() {
        require(bool(input_.pending_read()),"owned software acquisition lost its actual read token");
        record_completion(timeline_.progress.complete_input());
    }
    void acquire(const Tick& tick) {
        if (tick.requested) {
            require(tick.requested.owner==&input_ && tick.requested.serial>last_read_serial_,
                "actual Input retrace read request rejected or reused");
            last_read_serial_=tick.requested.serial;++e_.read_requests;
            if (!held_read_) held_read_=tick.requested;
        }
        if (const auto pending=input_.pending_read())
            require(pending.owner==&input_ && pending.serial==last_read_serial_,
                "in-flight acquisition identity changed without completion");
        e_.read_skips+=tick.read_skips;
        if (tick.completed) record_completion(tick);
    }
    void inspect_backpressure(const Tick& tick) {
        if (backpressure_==Backpressure::offered) {
            const auto view=application_.view();
            require(scene_==0 && view.startup && view.startup->updates()==0 && clock_.stats().updates==0 &&
                clock_.buffered_retraces()==0 && clock_.stats().submissions==0 && !input_.pending_update() &&
                input_.pending_read()==held_read_ && e_.read_requests==1 && clock_.stats().dropped_retraces>=4,
                "Runtime did not retain its genuinely claimed GTL update behind the withheld Input read");
            claim_ordinal_=timeline_.progress.ordinal();claim_audio_=timeline_.audio.session().accepted_frames();
            e_.blocked_claim=true;backpressure_=Backpressure::claimed;
        } else if (backpressure_==Backpressure::claimed) {
            const auto view=application_.view();
            require(view.startup && view.startup->updates()==0 && clock_.stats().updates==0 &&
                clock_.stats().submissions==0 && input_.pending_read()==held_read_ && e_.read_requests==1 &&
                clock_.buffered_retraces()<=4 && !input_.pending_update(),
                "withheld acquisition advanced Source/GTL, duplicated a read or lost its update claim");
            if (timeline_.progress.ordinal()-claim_ordinal_>=8 && timeline_.audio.session().accepted_frames()>claim_audio_) {
                e_.input_hold_ticks=timeline_.progress.ordinal()-claim_ordinal_;
                e_.input_hold_audio=timeline_.audio.session().accepted_frames()-claim_audio_;
                require(e_.read_skips>=7,"coalesced actual retraces did not exercise single-read-in-flight admission");
                complete_read();
                require(input_.needs_publication(),"real held read did not retain its unpublished sample");
                require(application_.pump(Timeline::raw(tick)),application_.message());
                const auto resumed=application_.view();
                require(resumed.startup && resumed.startup->updates()==1 && clock_.stats().updates==1 &&
                    !input_.pending_read() && !input_.pending_update() && !input_.needs_publication(),
                    "actual read completion failed to resume exactly the retained Source/GTL update");
                observe_update();e_.resumed_claim=true;backpressure_=Backpressure::normal;
            }
        }
    }
    void flag16(bool expected) {
        const auto snapshot=state_.save()->snapshot();
        require(bool(snapshot),"actual profile snapshot unavailable");
        const auto flag=snapshot.value.player_flag(16);
        require(flag && flag.value==expected,"PFID16 crossed the wrong actual Name retirement boundary");
        require(snapshot.value.generation()==0,"new-game/Name/Oak implicitly committed a durable profile");
    }
    void inspect_entry() {
        const auto view=application_.view();
        if (!view.entry) return;
        const auto entry=*view.entry; // Value only; RuntimeView pointers expire at the next pump.
        if (entry.serial==last_entry_) return;
        if(continuous_campaign(e_) && e_.entries>=(e_.saved_input?3u:4u)) {inspect_campaign_entry(view);return;}
        if(e_.saved_input && e_.entries==2) {
            const bool admitted=entry.serial>last_entry_ && entry.operation==ISLE_APPLICATION_ENTRY_OAKS_LAB &&
                entry.argument==11 && view.oak && e_.initial_continue && e_.boot_loaded_input &&
                e_.initial_title_retirements==1 && e_.initial_title_result==11 &&
                e_.initial_title_notices==2 && (state_.scene_notices()&2u) &&
                state_.initialized() && state_.save()==persistent_save_ &&
                state_.save_initialization()==initialization_ &&
                clock_.stats().submissions==clock_.stats().terminals;
            if(!admitted) {
                char message[512];
                std::snprintf(message,sizeof(message),
                    "loaded ingress lacks retired Title exit11/notice2 and Oak11: serial=%llu last=%llu operation=%d argument=%u oak=%d Continue=%d Boot=%d retired=%llu result=%d Title_notices=%u State_notices=%u initialized=%d same_save=%d same_init=%d GPU=%llu/%llu",
                    static_cast<unsigned long long>(entry.serial),static_cast<unsigned long long>(last_entry_),
                    int(entry.operation),entry.argument,int(bool(view.oak)),int(e_.initial_continue),int(e_.boot_loaded_input),
                    static_cast<unsigned long long>(e_.initial_title_retirements),e_.initial_title_result,
                    e_.initial_title_notices,state_.scene_notices(),int(state_.initialized()),
                    int(state_.save()==persistent_save_),int(state_.save_initialization()==initialization_),
                    static_cast<unsigned long long>(clock_.stats().submissions),
                    static_cast<unsigned long long>(clock_.stats().terminals));
                throw std::runtime_error(message);
            }
            e_.initial_oak_serial=entry.serial;++e_.entries;last_entry_=entry.serial;
            scene_=3;controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
            return;
        }
        if (e_.mode==Mode::native_course && (e_.entries==4 ||
            ((e_.empty_course || e_.rainbow_retry.requested) && e_.entries==5))) {
            constexpr std::array course_operations{ISLE_APPLICATION_ENTRY_BEACH,ISLE_APPLICATION_ENTRY_TUNNEL,
                ISLE_APPLICATION_ENTRY_VOLCANO,ISLE_APPLICATION_ENTRY_RIVER,ISLE_APPLICATION_ENTRY_CAVE,
                ISLE_APPLICATION_ENTRY_VALLEY,ISLE_APPLICATION_ENTRY_RAINBOW};
            require(entry.serial>last_entry_ && state_.initialized() && state_.save()==persistent_save_ &&
                clock_.stats().submissions==clock_.stats().terminals,
                "actual course Manager handoff changed canonical profile or bypassed GPU retirement");
            if(e_.entries==4) {
                require(entry.argument==std::uint32_t(e_.requested_course) &&
                    entry.operation==course_operations[std::size_t(e_.requested_course)] && e_.oak_result,
                    "actual Oak course selection did not reach requested Original course owner");
                flag16(true);
                observe_apple_gear(e_,*state_.save(),0);
                if(e_.capture_goal==isle::private_course::CaptureGoal::lapras_photographs) {
                    require(e_.campaign_first_unlock && e_.requested_course==0 && e_.unseeded_profile &&
                        !e_.authored_course_profile,"campaign-lapras requires genuine unseeded Beach entry");
                    int flags=0;
                    for(unsigned flag=0;flag<3;++flag) {
                        const auto value=state_.save()->player_flag(flag);
                        require(bool(value),"campaign-lapras entry gear unavailable");
                        if(value.value)flags|=1<<flag;
                    }
                    e_.lapras_entry_gear=flags;
                    require(flags==0,"campaign-lapras fresh entry inherited gear");
                }
                course_epoch_=entry.serial;
            } else if(e_.rainbow_retry.requested) {
                require(e_.rainbow_retry.retirements==1 && e_.rainbow_retry.detached &&
                    retry_input_==RetryInput::exiting && entry.serial==course_epoch_+1,
                    "Rainbow Retry failed to retire the first owner with result6 and admit the next serial");
            } else require(e_.entries==5 && e_.empty_course && view.oak &&
                entry.operation==ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument==13,
                "natural empty Source course did not admit actual Original Oak13");
            ++e_.entries;scene_=scene_count+2;last_entry_=entry.serial;
            controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
            if(e_.rainbow_retry.requested) {
                observe_rainbow_entry(view,e_.entries-5);
                return;
            }
            course_probe_->update(view,e_.course_updates);
            if(e_.entries==6) {
                require(course_probe_->completed(),"post-course admission lacks actual joined natural Source course receipt");
                e_.course_api_completed=true;stop_requested_=true;
            }
            std::cout<<"original_course_entry serial="<<entry.serial<<" operation="<<int(entry.operation)
                <<" argument="<<entry.argument<<" requested_course="<<e_.requested_course
                <<" naturally_completed="<<e_.course_api_completed<<std::endl;
            return;
        }
        if (menu_mode(e_.mode) && e_.entries>=4) {
            require(entry.serial>last_entry_ && e_.menu_entries<32 &&
                state_.initialized() && state_.save()==persistent_save_ &&
                clock_.stats().submissions==clock_.stats().terminals,
                "original menu Manager entry regressed, exceeded its bound or bypassed canonical/GPU ownership");
            const bool title=entry.operation==ISLE_APPLICATION_ENTRY_TITLE && entry.argument==8 && view.startup;
            const bool oak=entry.operation==ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument==13 && view.oak;
            const bool menu=view.post && (entry.argument==12 || entry.argument==14 || entry.argument==22 ||
                entry.argument==23 || entry.argument==24 || (entry.argument>=17 && entry.argument<=20));
            require(title || oak || menu,"original Manager selected an unexpected authored-save menu route");
            ++e_.entries;++e_.menu_entries;scene_=scene_count+2;last_entry_=entry.serial;menu_visit_updates_=0;
            gallery_title_stage_=0;gallery_title_stable_=0;
            controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
            if ((e_.menu_qualified&menu_target(e_.mode))==menu_target(e_.mode)) stop_requested_=true;
            std::cout<<"original_menu_entry serial="<<entry.serial<<" operation="<<int(entry.operation)
                <<" argument="<<entry.argument<<" qualified_mask="<<e_.menu_qualified<<std::endl;
            return;
        }
        if(post_course_mode(e_) && e_.post.returned && e_.entries>=8) {
            auto& p=e_.post;
            require(entry.serial>last_entry_ && p.oak_saved && p.oak_exit_observed && !view.oak &&
                clock_.stats().submissions==clock_.stats().terminals,
                "saved Oak continuation bypassed its actual Source exit/owner/graphics retirement");
            if(entry.argument==18 && view.post && view.post->credits_source()) {
                require(e_.entries==8 && !p.credits_serial && p.oak_result==18,
                    "actual Mew Oak continuation did not select its first genuine Credits18");
                p.credits_serial=entry.serial;scene_=scene_count+3;
            } else {
                require(entry.operation==ISLE_APPLICATION_ENTRY_TITLE && entry.argument==8 && view.startup &&
                    (p.credits_serial?(e_.entries==9 && p.credits_joined && p.credits_result==8):
                        (e_.entries==8 && p.oak_result==8)),
                    "actual saved Source continuation did not enter genuine Title8");
                p.title_serial=entry.serial;scene_=scene_count+4;
            }
            ++e_.entries;last_entry_=entry.serial;hold_post_input();post_pulse_=PostPulse::releasing;
            write_post_row("SavedSourceContinuation",entry.serial,0);
            return;
        }
        if (e_.entries>=scene_count) {
            const auto index=static_cast<std::size_t>(e_.entries-scene_count);
            require(post_course_mode(e_) && index<3 && entry.serial>last_entry_,
                "unexpected original Manager post-course entry");
            if(index==0 && course_probe_) {
                course_probe_->update(view,e_.course_updates);
                e_.course_api_completed=course_probe_->completed();
            }
            require(index==0?(entry.operation==ISLE_APPLICATION_ENTRY_CAMERA_CHECK && entry.argument==9 && view.post &&
                (course_probe_?e_.course_api_completed:(e_.course.post_scene_verified && e_.course.retired_result==9))):
                index==1?(entry.operation==ISLE_APPLICATION_ENTRY_PHOTO_CHECK && entry.argument==15 && view.post &&
                    e_.post.joined[0] && e_.post.results[0]==15):
                    (entry.operation==ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument==13 && view.oak &&
                        e_.post.joined[1] && e_.post.results[1]==13),
                "original post-course result/typed owner/retirement/Manager handoff mismatch");
            ++e_.entries;scene_=scene_count+index;last_entry_=entry.serial;
            post_pulse_=PostPulse::releasing;
            post_stage_=index==0?PostStage::choose:index==1?PostStage::photo_intro:PostStage::oak_admitted;
            controller_.buttons=0;controller_.stick_x=controller_.stick_y=0;
            require(clock_.stats().submissions==clock_.stats().terminals,"post-course Manager bypassed actual GPU terminal");
            if (index<2) {
                e_.post.serial[index]=entry.serial;
                if (index==0) {
                    e_.course.next_serial=entry.serial;e_.course.next_operation=entry.operation;e_.course.next_argument=entry.argument;
                    read_report(e_.post.report_before,e_.post.score_before);
                }
                read_report(e_.post.report_after,e_.post.score_after);
            } else {
                e_.post.oak_serial=entry.serial;
                const auto saved=state_.save()->snapshot();
                require(bool(saved),"actual returned Oak canonical save baseline unavailable");
                observe_apple_gear(e_,saved.value,2);
                e_.post.save_generation_before=saved.value.generation();
                read_report(e_.post.report_after,e_.post.score_after);
                e_.post.returned=true;
            }
            write_post_row("ManagerEntry",entry.serial,0);
            return;
        }
        require(e_.entries<scene_count && entry.serial>last_entry_ && entry.operation==operations[e_.entries],
            ("original Manager entry sequence was skipped, replayed or substituted: actual serial="+
             std::to_string(entry.serial)+" operation="+std::to_string(int(entry.operation))+
             " argument="+std::to_string(entry.argument)+" accepted_entries="+std::to_string(e_.entries)+
             " retired_Beach_result="+std::to_string(e_.course.retired_result)+
             " retired_Beach_output="+std::to_string(e_.course.retired_output_scene)+
             " verified_retirement="+std::to_string(e_.course.post_scene_verified)+
             " end_reason="+std::to_string(e_.course.retired_end_reason)+
             " photos="+std::to_string(e_.course.photos)+" qualifying="+std::to_string(e_.course.qualifying_photos)+
             " shutter_presses="+std::to_string(e_.course.shutter_presses)+
             " drive="+std::to_string(e_.course.drive_calls)+" gate_intro="+std::to_string(e_.course.gate_intro)+
             " gate_controls="+std::to_string(e_.course.gate_controls)+" gate_outro="+std::to_string(e_.course.gate_outro)+
             " focus_present="+std::to_string(e_.course.focus_present)+" focus_subject="+std::to_string(e_.course.focus_subject)+
             " focus_qualified="+std::to_string(e_.course.focus_qualified)+" zoom_ready="+std::to_string(e_.course.zoom_ready)+
             " cooldown_ready="+std::to_string(e_.course.shutter_ready)+
             " last_direction="+std::to_string(e_.course.last_direction)+" last_zoom="+std::to_string(e_.course.last_zoom_target)+
             " last_cooldown="+std::to_string(e_.course.last_cooldown)+" last_disabled="+std::to_string(e_.course.last_input_disabled)+
             " last_controls="+std::to_string(e_.course.last_controls)+" last_focus="+std::to_string(e_.course.last_focus_id)+
             " last_buttons="+std::to_string(e_.course.last_source_buttons)).c_str());
        scene_=static_cast<std::size_t>(e_.entries++);last_entry_=entry.serial;stable_update_=0;controller_.buttons=0;
        controller_.stick_x=controller_.stick_y=0;
        require(unsigned(bool(view.startup))+unsigned(bool(view.name))+unsigned(bool(view.oak))+unsigned(bool(view.beach))==1,
            "Runtime exposed overlapping or missing actual scene owners");
        if (scene_==0) {
            require(view.startup && view.startup->phase()==startup::Phase::logo && !state_.initialization_attempted(),
                "original Boot did not precede profile initialization");
        } else {
            require(state_.initialized() && state_.save() && state_.save()==persistent_save_ &&
                state_.save_initialization()==initialization_ && clock_.stats().submissions==clock_.stats().terminals,
                "original scene handoff replaced the profile or bypassed actual prior graphics retirement");
            if (scene_==1) {
                require(entry.argument==8 && view.startup && e_.boot_complete,"original Boot did not dispatch actual Title8");
                if(e_.saved_input) {
                    require(e_.boot_loaded_input,"loaded Title preceded exact independent Boot baseline");
                    e_.initial_title_serial=entry.serial;
                } else flag16(false);
            } else if (scene_==2) {
                require(entry.argument==0 && view.name && e_.menu_result && (state_.scene_notices()&1u),
                    "original new-game menu result0/notice1 did not dispatch Name0");flag16(false);
            } else if (scene_==3) {
                require(entry.argument==11 && view.oak && saved_name_ && (state_.scene_notices()&1u),
                    "actual Name result11 did not dispatch first-meet Oak");flag16(true);
                const auto snapshot=state_.save()->snapshot();
                require(snapshot && std::equal(snapshot.value.player_name().begin(),snapshot.value.player_name().end(),
                    reinterpret_cast<const std::byte*>(confirmed_name_.data())),"Name/Oak handoff lost actual full16-byte source name");
            } else {
                require(entry.argument==0 && view.beach && e_.oak_result && !(state_.scene_notices()&1u),
                    "confirmed original Oak course0 did not enter actual Beach0");flag16(true);
                const auto& source=view.beach->source();
                require(view.beach->status()==isle::beach::LifecycleStatus::running && source.status==ISLE_GAME_OK &&
                    source.running && source.scene_requested && !source.completed && !source.scene_completion_ready &&
                    source.player && source.player->game && source.player->object && source.player->camera && source.player->photo &&
                    source.screen.width==320 && source.screen.height==240 && source.scene_setup.contexts==2 && !view.beach->result(),
                    "Beach ingress lacks genuine original C setup, Root/camera/Photo owners or a running native scene");
                course_epoch_=entry.serial;
            }
        }
    }
    void observe_rainbow_entry(const app::RuntimeView& view,std::size_t index) {
        const auto* owner=view.rainbow;
        require(owner && view.entry->operation==ISLE_APPLICATION_ENTRY_RAINBOW && view.entry->argument==6 &&
            owner->status()==isle::rainbow::LifecycleStatus::running && !owner->result() &&
            owner->error()==ISLE_GAME_OK && owner->actors_source().phase==ISLE_RAINBOW_ACTOR_ACTIVE &&
            owner->source().running && !owner->source().completed && !owner->source().scene_completion_ready &&
            !clock_.stopping() && !clock_.stopped() && !owner->completed_frame() &&
            clock_.frame()==0 && clock_.drawn_frames()==0 &&
            clock_.stats().submissions==clock_.stats().terminals,
            "Rainbow admission lacked a fresh active Actor/GTL owner without a result");
        const auto* player=owner->source().player;
        require(player && player->photo && player->photo->owner,
            "Rainbow admission lacked a live Player/Photo binding");
        const auto& photos=*player->photo;
        const auto identity=reinterpret_cast<std::uintptr_t>(&photos);
        if(index==0) retry_photos_identity_=identity;
        else {
            IslePlayerPhotoFocus focus{};
            require(identity==retry_photos_identity_ && photos.gPhotoCount==retry_roll_count_ &&
                photos.PokemonDetector_TakenPhotoIndex==0 &&
                isle_player_photo_published_focus(player->photo,&focus)==ISLE_GAME_OK && !focus.present && !focus.object,
                "Rainbow Retry did not retain application Photos with fresh published Detector state");
            for(std::size_t i=0;i<retry_headers_.size();++i) {
                const auto& context=photos.PokemonDetector_Photo[i];
                std::array<std::byte,0x3a0> header;
                isle::player::encode_photo(context.main,header);
                require(header==retry_headers_[i] && !context.pokemonInFocus &&
                    std::none_of(std::begin(context.pokemonObjects),std::end(context.pokemonObjects),
                        [](const auto* object){return object!=nullptr;}),
                    "Rainbow Retry lost captured Photo values or retained stale Detector membership");
            }
            e_.rainbow_retry.fresh_detector=true;
        }
        auto& entry=e_.rainbow_retry.entry[index];
        entry.serial=view.entry->serial;
        entry.intro=owner->source().D_8034B674_82ADE4 && !owner->source().D_8034B670_82ADE0;
    }
    void drive_rainbow_retry(const app::RuntimeView& view) {
        auto& retry=e_.rainbow_retry;
        const bool second=retry.entry[1].serial!=0;
        auto& entry=retry.entry[second?1:0];
        require(view.rainbow && view.entry->serial==entry.serial && ++entry.updates<=1800,
            "Rainbow Retry lost its admitted owner or exceeded its per-entry update bound");
        const auto& source=view.rainbow->source();
        entry.intro|=source.D_8034B674_82ADE4 && !source.D_8034B670_82ADE0;
        const auto* player=source.player;
        if(!player) return; // A retiring first owner no longer runs Player.
        const auto& pad=player->input;
        entry.controls|=entry.intro && source.D_8034B670_82ADE0==1 &&
            player->D_80382D04_523114 && !player->IsInputDisabled && !player->IsPaused &&
            !pad.current_buttons && pad.stick_x==0 && pad.stick_y==0;
        if(second) return;
        const auto armed=[&](int selection) {
            return player->IsPaused && player->PauseCurrentSelection==selection &&
                !player->PauseButtonPressTimeout && player->Pause_StickReleased &&
                !pad.current_buttons && pad.stick_y==0;
        };
        switch(retry_input_) {
        case RetryInput::gameplay:
            if(entry.presented) {
                controller_.buttons=button_start;
                retry_input_=RetryInput::pause;
            }
            break;
        case RetryInput::pause:
            if(player->IsPaused) controller_.buttons=0;
            if(armed(0)) {
                require(player->photo && player->photo->owner &&
                    reinterpret_cast<std::uintptr_t>(player->photo)==retry_photos_identity_,
                    "paused Rainbow lost application Photos before Retry");
                // Pause has disabled capture; take value snapshots before the fade.
                const auto& contexts=player->photo->PokemonDetector_Photo;
                require(contexts[0].main.levelID==6 || contexts[1].main.levelID==6,
                    "paused Rainbow did not retain a genuine first-owner Detector capture");
                retry_roll_count_=player->photo->gPhotoCount;
                for(std::size_t i=0;i<retry_headers_.size();++i)
                    isle::player::encode_photo(player->photo->PokemonDetector_Photo[i].main,retry_headers_[i]);
                controller_.stick_y=-60;
                retry_input_=RetryInput::down_one;
            }
            break;
        case RetryInput::down_one:
        case RetryInput::down_two: {
            const bool first=retry_input_==RetryInput::down_one;
            if(player->IsPaused && player->PauseCurrentSelection==(first?1:2) &&
                !player->Pause_StickReleased) {
                controller_.stick_y=0;
                retry_input_=first?RetryInput::rearm_one:RetryInput::rearm_two;
            }
            break;
        }
        case RetryInput::rearm_one:
            if(armed(1)) {
                controller_.stick_y=-60;
                retry_input_=RetryInput::down_two;
            }
            break;
        case RetryInput::rearm_two:
            if(armed(2)) {
                controller_.buttons=button_a;
                retry_input_=RetryInput::confirm;
            }
            break;
        case RetryInput::confirm:
            if(!player->IsPaused && player->D_80382D44_523154) {
                controller_.buttons=0;
                retry_input_=RetryInput::exiting;
            }
            break;
        case RetryInput::exiting: break;
        }
    }
    void finish_volcano_music() {
        const auto view=application_.view();
        require(view.volcano && view.entry && view.entry->serial==course_epoch_ && !clock_.stopping() && !clock_.stopped(),
            "Volcano owner stopped before the focused music predicate");
        const auto& session=timeline_.audio.session();
        const auto accepted=session.accepted_frames();
        const auto epoch=session.source_frame_epoch();
        if(!e_.volcano_control_epoch) {
            if(epoch!=e_.volcano_request_epoch)e_.volcano_control_epoch=epoch;
            return;
        }
        if(!e_.volcano_synthesis_epoch) {
            if(epoch==e_.volcano_control_epoch)return;
            // GAME advances song controls after building. Wait for a further
            // build, then exclude all PCM accepted before observing that build.
            e_.volcano_synthesis_epoch=epoch;
            e_.volcano_pcm_floor=accepted;
            return;
        }
        if(accepted<=e_.volcano_pcm_floor)return;
        e_.volcano_pcm_after_synthesis=accepted-e_.volcano_pcm_floor;
        // The Runtime pump and frame consumer have returned. Leave the live
        // course to the ordinary close_application cancellation path.
        e_.volcano_music_cancel=true;
        stop_requested_=true;
    }
    void observe_update() {
        if (scene_>=scene_count) {
            const auto view=application_.view();
            if (e_.mode==Mode::native_course && view.entry && native_course_operation(view.entry->operation)) {
                ++e_.course_updates;
                if(e_.rainbow_retry.requested) {
                    drive_rainbow_retry(view);
                    return;
                }
                course_probe_->update(view,e_.course_updates);
                if(e_.volcano_music_only && !e_.volcano_restored_update && course_probe_->volcano_music_restored()) {
                    e_.volcano_restored_update=e_.course_updates;
                    e_.volcano_request_epoch=timeline_.audio.session().source_frame_epoch();
                }
                return;
            }
            if (menu_mode(e_.mode)) {
                ++e_.menu_updates;++menu_visit_updates_;
                require(view.entry,"actual menu update lost its original Manager entry");
                if (view.post) menu_probe_->update(*view.post,static_cast<std::int32_t>(view.entry->argument),menu_visit_updates_);
                else if (view.oak) drive_oak(*view.oak);
                else if (view.startup) drive_gallery_title(*view.startup);
                return;
            }
            if (post_course_mode(e_) && view.post && view.post->credits_source()) {
                ++e_.post.credits_updates;
                require(e_.post.credits_updates<=12000 && view.post->error()==ISLE_GAME_OK,
                    "actual Source Credits18 failed or exceeded its existing full-sequence failure bound");
                const auto* credits=view.post->credits_source();
                const bool ready=release_post_pulse();
                // Credits18 has no early-skip process: Original polls A/Start
                // only after its complete sequence and final180-frame wait.
                if(ready && e_.post.credits_visible && credits->worker && !credits->worker->main_excluded())
                    request_post_pulse(button_start);
            } else if (view.post) drive_post(*view.post);
            else if (post_course_mode(e_) && view.oak) drive_returned_oak(*view.oak);
            else if (post_course_mode(e_) && view.startup && e_.post.title_serial) {
                ++e_.post.title_updates;
                const auto* ui=view.startup->menu_ui();
                require(ui,"actual saved Title8 lost its Source UI");
                e_.post.title_state=ui->source_state();
                const bool ready=release_post_pulse();
                if(continuous_campaign(e_) && !campaign_route_finished() && e_.post.title_presented) {
                    if(ready && campaign_title_stage_==0 && e_.post.title_state==2) {
                        request_post_pulse(button_a);campaign_title_stage_=1;
                        campaign_title_stable_=e_.post.title_updates;
                    } else if(ready && campaign_title_stage_==1 && e_.post.title_state==3 &&
                        e_.post.title_updates-campaign_title_stable_>=30) {
                        request_post_pulse(button_a);campaign_title_stage_=2;
                    }
                } else if(ready && e_.post.title_picture && e_.post.title_state!=2)request_post_pulse(button_start);
            }
            return;
        }
        ++e_.updates[scene_];
        const auto view=application_.view();
        if (scene_==0) {
            require(view.startup,"Boot update lost actual startup owner");
            if (view.startup->updates()==1) {
                require(!state_.initialization_attempted() && view.startup->save_initialization()==nullptr,
                    "actual Boot initialized the profile before its first source wait");e_.boot_wait=true;
            }
            if (view.startup->updates()==2) {
                require(state_.initialized() && state_.save_initialization() && *state_.save_initialization(),
                    e_.saved_input?"actual Boot did not initialize the copied saved profile after its first wait":
                        "actual Boot did not initialize its missing-only profile after the first wait");
                persistent_save_=state_.save();initialization_=state_.save_initialization();
                if(e_.saved_input) {
                    const auto actual=state_.save()->snapshot();
                    require(bool(actual),"actual Boot loaded snapshot unavailable");
                    e_.saved_input->require_boot_load(*initialization_,actual.value);
                    if(e_.resume_explicit_course>=0) {
                        const auto known=actual.value.selected_course();
                        const auto unlocked=actual.value.unlocked_course();
                        require(known && known.value>=static_cast<std::uint32_t>(e_.resume_explicit_course) &&
                            unlocked && unlocked.value>=e_.resume_explicit_course,
                            "campaign-resume-one explicit course is not known and unlocked in actual loaded profile");
                    }
                    e_.boot_loaded_input=true;
                    e_.saved_input->write_evidence(std::cout);
                    std::cout<<"actual_Boot_ready_exact_independent_saved_baseline=passed"
                        <<" scheduling_epoch=NEW_diagnostic_history_NOT_inherited_trips"
                        <<" initial_policy_course="<<e_.requested_course
                        <<" initial_policy_goal="<<static_cast<int>(e_.capture_goal)<<std::endl;
                }
            }
            if (view.startup->phase()==startup::Phase::boot_complete) e_.boot_complete=true;
        } else if (scene_==1) drive_menu(*view.startup);
        else if (scene_==2) drive_name(*view.name);
        else if (scene_==3) drive_oak(*view.oak);
        else {
            require(view.beach && (view.beach->status()==isle::beach::LifecycleStatus::running ||
                (e_.mode==Mode::course && view.beach->status()==isle::beach::LifecycleStatus::retiring)),
                "Beach unexpectedly completed or failed instead of running original native C updates");
            const auto* player=view.beach->source().player;
            require(player && player->status==ISLE_GAME_OK,"actual Beach Root Source failed");
            const IsleGameCameraParameters* parameters=nullptr;
            require(isle_game_camera_parameters(player->game,player->camera,&parameters)==ISLE_GAME_OK && parameters,
                "actual Beach camera observation missing");
            std::array<float,6> camera{};
            std::copy_n(parameters->look_at.eye,3,camera.begin());
            std::copy_n(parameters->look_at.at,3,camera.begin()+3);
            if (have_camera_ && camera!=last_camera_) ++e_.beach_camera_changes;
            last_camera_=camera;have_camera_=true;
            if (e_.mode==Mode::course) drive_course(*player);
        }
    }
    void drive_menu(const startup::Runtime& runtime) {
        const auto* ui=runtime.menu_ui();
        require(ui,"actual Title update lost source UI");
        const auto state=ui->source_state();
        const auto updates=e_.updates[1];
        if(e_.saved_input) {
            const auto press=[&](std::uint16_t buttons,unsigned next) {
                controller_.buttons=buttons;menu_stage_=next;stable_update_=updates;
            };
            if(menu_stage_==0 && e_.captured[1])press(button_start,1);
            else if(menu_stage_==1 && state==2)press(0,2);
            else if(menu_stage_==2 && updates-stable_update_>=30)press(button_a,3);
            else if(menu_stage_==3 && state==3)press(0,4);
            else if(menu_stage_==4 && updates-stable_update_>=30 && e_.captured[2])press(button_a,5);
            if(runtime.phase()==startup::Phase::scene_exit) {
                require(menu_stage_==5 && runtime.exit().scene==isle::menu::scene::SourceScene::oaks_lab &&
                    runtime.exit().entry_flags==2 && (state_.scene_notices()&2u),
                    "actual saved Title did not emit Oak11/notice2");
                e_.initial_title_notices=runtime.exit().entry_flags;e_.initial_continue=true;
                controller_.buttons=0;
            }
            return;
        }
        const auto press=[&](std::uint16_t buttons,unsigned next) {controller_.buttons=buttons;menu_stage_=next;stable_update_=updates;};
        if (menu_stage_==0 && e_.captured[1]) press(button_start,1);
        else if (menu_stage_==1 && state==2) press(0,2);
        else if (menu_stage_==2 && updates-stable_update_>=30) press(button_a,3);
        else if (menu_stage_==3 && state==3) press(0,4);
        else if (menu_stage_==4 && updates-stable_update_>=30 && e_.captured[2]) press(button_b,5);
        else if (menu_stage_==5 && state==2) press(0,6);
        else if (menu_stage_==6 && updates-stable_update_>=30) press(button_start,7);
        else if (menu_stage_==7 && state==3) press(0,8);
        else if (menu_stage_==8 && updates-stable_update_>=30) press(button_a,9);
        if (runtime.phase()==startup::Phase::scene_exit) {
            require(menu_stage_==9 && runtime.exit().scene==isle::menu::scene::SourceScene::beach &&
                runtime.exit().entry_flags==1 && (state_.scene_notices()&1u),
                "actual fresh new-game menu did not emit Source result0/notice1");
            controller_.buttons=0;e_.menu_result=true;
        }
    }
    void drive_name(const isle::new_game::Scene& name) {
        const auto view=name.observation();
        flag16(false);
        if (name_stage_==0 && view.controls_ready && e_.captured[3]) {controller_.buttons=button_b;name_stage_=1;}
        else if (name_stage_==1 && view.row==19 && view.column==2) {controller_.buttons=0;name_stage_=2;stable_update_=e_.updates[2];}
        else if (name_stage_==2 && e_.updates[2]-stable_update_>=2) {controller_.buttons=button_a;name_stage_=3;}
        if (view.confirming && !view.confirmed) {
            require(name_stage_==3,"actual empty-name End confirmation bypassed UI navigation");
            controller_.buttons=0;e_.name_confirming=true;
        }
        if (view.confirmed) {
            require(e_.name_confirming && view.name[0]!=0 && view.name[8]==0,
                "actual Name skipped its one-update confirmation/default-name rule");
            confirmed_name_=view.name;saved_name_=true;e_.name_confirmed=true;controller_.buttons=0;
            if(e_.mode==Mode::native_course && !e_.campaign_first_unlock &&
                (!continuous_campaign(e_) || e_.campaign_empty) && !e_.authored_course_profile) {
                // AUTHORED access/gear initialization after actual Name only.
                // apple_evolution authors course2 plus Apple, never a natural
                // reward, captured roll or Report; later Source rewards stay.
                isle::private_course::seed_progress(state_,e_.requested_course,e_.capture_goal);
                e_.authored_course_profile=true;
                if(e_.capture_goal==isle::private_course::CaptureGoal::apple_evolution)
                    e_.apple_profile=state_.save();
            }
            if((e_.campaign_first_unlock || e_.full_campaign || e_.campaign_retained) && !e_.unseeded_profile) {
                const auto snapshot=state_.save()->snapshot();
                require(bool(snapshot),"fresh campaign canonical profile unavailable");
                const auto unlocked=snapshot.value.unlocked_course();
                const auto known=snapshot.value.selected_course();
                int count=0;std::int64_t points=0;read_report(count,points);
                require(unlocked && unlocked.value==0 && known && known.value==0 && count==0 && points==0 &&
                    snapshot.value.generation()==0,"campaign did not begin with actual unseeded canonical progress");
                for(const unsigned flag:{0u,1u,2u,5u}) {
                    const auto value=snapshot.value.player_flag(flag);
                    require(value && !value.value,"fresh campaign inherited an authored ability");
                }
                e_.unseeded_profile=true;
            }
            if (menu_mode(e_.mode) && !e_.authored_menu_inputs) {
                // Explicit authored canonical saved-profile inputs, installed
                // outside Source after real Name confirmation, before Oak's
                // owner exists. Manager entries and SDK output remain original.
                app::Photos photos(snapshot_,*state_.save());
                isle::private_post_course::seed(photos,state_);
                require(!state_.save()->set_player_flag(7,true),"authored Report-unlocked flag rejected");
                const auto credit=credit_argument(e_.mode);
                if (credit==17) {
                    require(!state_.save()->set_player_flag(14,true),"authored completed-profile flag rejected");
                    state_.add_scene_notices(0x80000);
                } else if (credit==18) state_.add_scene_notices(0x40000);
                else if (credit==19) state_.add_scene_notices(0x40);
                e_.authored_menu_inputs=true;
            }
        }
    }
    void drive_gallery_title(const startup::Runtime& runtime) {
        const auto* ui=runtime.menu_ui();
        require(ui,"actual saved-profile Title lost its original menu UI");
        const auto source=ui->source_state();
        const auto press=[&](std::uint16_t buttons,unsigned stage) {
            controller_.buttons=buttons;gallery_title_stage_=stage;gallery_title_stable_=menu_visit_updates_;
        };
        if (gallery_title_stage_==0 && runtime.updates()>=100) press(button_start,1);
        else if (gallery_title_stage_==1 && source==2) press(0,2);
        else if (gallery_title_stage_==2 && menu_visit_updates_-gallery_title_stable_>=30) press(button_a,3);
        else if (gallery_title_stage_==3 && source==3) press(0,4);
        else if (gallery_title_stage_==4 && menu_visit_updates_-gallery_title_stable_>=30) {
            controller_.stick_y=-60;gallery_title_stage_=5;gallery_title_stable_=menu_visit_updates_;
        } else if (gallery_title_stage_==5) {
            controller_.stick_y=0;gallery_title_stage_=6;gallery_title_stable_=menu_visit_updates_;
        } else if (gallery_title_stage_==6 && menu_visit_updates_-gallery_title_stable_>=30) press(button_a,7);
        if (runtime.phase()==startup::Phase::scene_exit) {
            require(gallery_title_stage_==7 && runtime.exit().scene==isle::menu::scene::SourceScene::gallery,
                "actual saved-profile Main Menu did not select original Gallery22");
            controller_.buttons=0;controller_.stick_y=0;
        }
    }
    void drive_oak(const isle::oaks_lab::Scene& oak) {
        using Phase=isle::oaks_lab::Phase;
        const auto view=oak.view();
        if(e_.resume_explicit_course>=0)
            require(e_.boot_loaded_input,
                "explicit saved-input course requires actual loaded and access-checked Boot profile before Oak input");
        if (menu_mode(e_.mode) || e_.mode==Mode::native_course) {
            ++oak_input_updates_;
            if (menu_oak_phase_!=int(view.phase) || menu_oak_slot_!=view.selected_slot) {
                menu_oak_phase_=int(view.phase);menu_oak_slot_=view.selected_slot;
                std::cout<<"menu_root_oak phase="<<menu_oak_phase_<<" slot="<<menu_oak_slot_
                    <<" commit_attempts="<<view.commit_attempts<<" result="<<view.source_result
                    <<" requested_buttons="<<controller_.buttons<<" requested_y="<<int(controller_.stick_y)<<std::endl;
            }
            if (view.exit_requested) {
                const auto expected=credit_argument(e_.mode);
                require(view.phase==Phase::complete &&
                    (e_.mode==Mode::native_course?view.source_result==e_.requested_course:
                     expected?view.source_result==expected:
                        view.source_result==12 || view.source_result==14 || view.source_result==8),
                    "actual Oak emitted an unexpected authored-save menu/credits result");
                controller_.buttons=0;controller_.stick_y=0;e_.oak_result=true;return;
            }
            if (oak_hold_until_ && oak_input_updates_>=oak_hold_until_) {
                controller_.buttons=0;controller_.stick_y=0;oak_hold_until_=0;
            }
            if (oak_hold_until_ || oak_input_updates_<oak_next_command_) return;
            const auto pulse=[&](std::uint16_t buttons,std::int8_t y=0) {
                controller_.buttons=buttons;controller_.stick_y=y;
                oak_hold_until_=oak_input_updates_+3;oak_next_command_=oak_input_updates_+24;
            };
            // A real held edge followed by released updates cannot leak the
            // last dialogue acknowledgment into a newly entered Lab menu.
            if (view.phase==Phase::page_wait || view.phase==Phase::save_prompt) pulse(button_a);
            else if(e_.mode==Mode::native_course && view.phase==Phase::courses) {
                if(view.selected_slot!=e_.requested_course)pulse(0,-60);
                else pulse(button_a);
            } else if(e_.mode==Mode::native_course && view.phase==Phase::confirmation)pulse(button_a);
            else if (view.phase==Phase::repeat_question || view.phase==Phase::keep_going ||
                     view.phase==Phase::courses || view.phase==Phase::confirmation) pulse(button_b);
            else if (view.phase==Phase::lab && e_.captured[4]) {
                require(!credit_argument(e_.mode),"authored completion notices did not select actual Oak credits route");
                const int target=e_.mode==Mode::native_course?0:!(e_.menu_qualified&1u)?1:!(e_.menu_qualified&2u)?6:7;
                if (view.selected_slot!=target) pulse(0,-60);
                else pulse(button_a);
            }
            return;
        }
        require(view.commit_attempts==0,"actual first-meet/course navigation implicitly saved");
        if (view.exit_requested) {
            require(oak_stage_==7 && view.phase==Phase::complete && view.source_result==0 &&
                view.first_meet_consumed && !(state_.scene_notices()&1u),"actual Oak emitted an unconfirmed/non-Beach source result");
            controller_.buttons=0;e_.oak_result=true;return;
        }
        // Every button press is separated by a genuine native update publishing
        // a released pad. No Scene method, Source record or result is modified.
        if (controller_.buttons) {controller_.buttons=0;return;}
        if (oak_stage_==0) {
            if (view.phase==Phase::dialogue || view.phase==Phase::page_wait) controller_.buttons=button_a;
            else if (view.phase==Phase::repeat_question) controller_.buttons=button_b;
            else if (view.phase==Phase::lab && e_.captured[4]) {controller_.buttons=button_a;oak_stage_=1;}
        } else if (oak_stage_==1 && view.phase==Phase::courses) {controller_.buttons=button_b;oak_stage_=2;}
        else if (oak_stage_==2 && view.phase==Phase::lab) {controller_.buttons=button_a;oak_stage_=3;}
        else if (oak_stage_==3 && view.phase==Phase::courses) {
            require(view.selected_slot==0,"fresh source profile selected a non-Beach course");controller_.buttons=button_a;oak_stage_=4;
        } else if (oak_stage_==4 && view.phase==Phase::confirmation) {controller_.buttons=button_b;oak_stage_=5;}
        else if (oak_stage_==5 && view.phase==Phase::courses) {controller_.buttons=button_a;oak_stage_=6;}
        else if (oak_stage_==6 && view.phase==Phase::confirmation) {controller_.buttons=button_a;oak_stage_=7;}
    }
    int capture_candidate(std::span<const std::byte> rgba) const {
        const auto view=application_.view();
        if (scene_==0 && !e_.captured[0] && view.startup && view.startup->logo_counter()>=10 && view.startup->logo_counter()<60 &&
            varied(rgba,0,0,320,240)) return 0;
        if (scene_==1 && view.startup && view.startup->menu_ui()) {
            const auto state=view.startup->menu_ui()->source_state();
            if (!e_.captured[1] && state==0 && view.startup->updates()>=100 && varied(rgba,0,0,320,240)) return 1;
            if (!e_.captured[2] && state==3 && e_.updates[1]-stable_update_>=30 && varied(rgba,0,0,320,240)) return 2;
        }
        if (scene_==2 && !e_.captured[3] && view.name && view.name->observation().controls_ready &&
            varied(rgba,23,20,83,220) && varied(rgba,96,21,280,120)) return 3;
        if (scene_==3 && !e_.captured[4] && view.oak && view.oak->view().printed_characters>=4 &&
            varied(rgba,100,34,192,120) && varied(rgba,104,173,296,220)) return 4;
        if (scene_==4 && !e_.captured[5] && e_.updates[4]>=16 && e_.beach_camera_changes && varied(rgba,0,0,320,240)) return 5;
        return -1;
    }
    int course_capture_candidate(std::span<const std::byte> rgba) const {
        if (e_.mode!=Mode::course || scene_!=4 || !varied(rgba,0,0,320,240)) return -1;
        const auto view=application_.view();
        if (!view.beach || !view.beach->source().player) return -1;
        const auto& player=*view.beach->source().player;
        if (!e_.course.captured[0] && e_.course.intro_finished && player.IsTutorialEnabled &&
            tutorial_message_displayed(player.ui)) return 0;
        if (!e_.course.captured[1] && e_.course.tutorial_input_released && e_.course.tutorial_stick_after_message &&
            !e_.course.outro_seen && e_.course.movement_changes>0) return 1;
        if (!e_.course.captured[2] && e_.course.outro_seen) return 2;
        return -1;
    }
    void consume_frame(const Tick& tick,bool from_run=true) {
        const auto frame=application_.completed_frame();
        if (!frame) return;
        require(frame.width==320 && frame.height==240 && frame.stride==1280 && frame.rgba.size()==320u*240u*4u && frame.ordinal,
            "actual Runtime completion lacks a complete new canonical RGBA frame");
        const bool fresh=last_frame_entry_!=last_entry_ || last_frame_ordinal_!=frame.ordinal;
        if (fresh) {
            auto& retry=e_.rainbow_retry;
            auto& retry_entry=retry.entry[retry.entry[1].serial?1:0];
            const bool retry_frame=retry.requested && retry_entry.serial && retry_entry.serial==last_entry_;
            if(retry_frame && retry_entry.controls && !retry_entry.frame_floor)
                retry_entry.frame_floor=frame.ordinal;
            const bool retry_gameplay=retry_frame && retry_entry.frame_floor &&
                frame.ordinal>retry_entry.frame_floor && varied(frame.rgba,0,0,320,240);
            require(!holding_frame_,"Runtime replaced the caller's unreleased completed frame");
            if (last_frame_entry_==last_entry_) require(frame.ordinal>last_frame_ordinal_,"actual canonical frame ordinal regressed");
            last_frame_entry_=last_entry_;last_frame_ordinal_=frame.ordinal;
            if (scene_<scene_count) ++e_.frames[scene_];
            else if (scene_<scene_count+2) ++e_.post.frames[scene_-scene_count];
            if (menu_mode(e_.mode) && scene_>=scene_count) ++e_.menu_frames;
            if(course_probe_ && scene_>=scene_count && !e_.course_api_completed)++e_.course_frames;
            if (!timeline_.host.presentation_pending()) {
                const int capture=capture_candidate(frame.rgba);
                const auto menu_view=application_.view();
                if (menu_probe_ && menu_view.post)
                    menu_probe_->frame(*menu_view.post,static_cast<std::int32_t>(menu_view.entry->argument),frame.ordinal);
                if(course_probe_ && scene_>=scene_count && !menu_view.post && !e_.course_api_completed)
                    course_probe_->frame(menu_view,frame.ordinal);
                int post_capture=-1;
                const auto view=application_.view();
                if (view.post) {
                    if (view.post->camera_source()) {
                        if (e_.post.marked>0) post_capture=1;
                        else if (intro_ready_ && !e_.post.captured[0]) {
                            if (!e_.post.frame_floor[0]) e_.post.frame_floor[0]=frame.ordinal;
                            if (frame.ordinal>e_.post.frame_floor[0]) post_capture=0;
                        }
                    }
                    else if (const auto* photo=view.post->photo_source()) {
                        observe_photo_identity(*photo);read_report(e_.post.report_after,e_.post.score_after);
                        observe_photo_display(*photo);
                        // The first completed generation at readiness can
                        // predate the held Source state. Only a subsequent
                        // genuine canonical frame may carry its capture tag.
                        if (assessment_visible_) {
                            observe_capture_readiness(2,1);
                            if (!e_.post.frame_floor[2]) e_.post.frame_floor[2]=frame.ordinal;
                        }
                        if (summary_ready_ && !e_.post.frame_floor[3]) e_.post.frame_floor[3]=frame.ordinal;
                        if (!e_.post.captured[2] && assessment_visible_ && frame.ordinal>e_.post.frame_floor[2]) post_capture=2;
                        else if (!e_.post.captured[3] && summary_ready_ && frame.ordinal>e_.post.frame_floor[3]) post_capture=3;
                    }
                }
                display_=Display{scene_,capture,course_capture_candidate(frame.rgba),post_capture,frame.ordinal};
                display_->entry_serial=view.entry?view.entry->serial:0;
                display_->rainbow_gameplay=retry_gameplay;
                if(view.post && view.post->camera_source() && photo_batch_.count() &&
                    photo_batch_.items()[batch_mark_].marked && !photo_batch_.items()[batch_mark_].mark_presented) {
                    auto& item=photo_batch_.items()[batch_mark_];
                    if(!item.mark_frame_floor)item.mark_frame_floor=frame.ordinal;
                    if(frame.ordinal>item.mark_frame_floor)display_->batch_mark=static_cast<int>(batch_mark_);
                }
                if(post_course_mode(e_) && view.oak && view.entry && view.entry->serial==e_.post.oak_serial) {
                    ++e_.post.oak_frames;
                    display_->oak_ready=view.oak->view().printed_characters>=4 &&
                        varied(frame.rgba,100,34,192,120) && varied(frame.rgba,104,173,296,220);
                }
                if(post_course_mode(e_) && view.entry && (view.entry->serial==e_.post.credits_serial ||
                    view.entry->serial==e_.post.title_serial)) {
                    display_->menu_varied=varied(frame.rgba,0,0,320,240);
                    if(view.entry->serial==e_.post.credits_serial)++e_.post.credits_frames;
                    else {
                        ++e_.post.title_frames;
                        display_->title_ready=view.startup && view.startup->menu_ui() &&
                            view.startup->menu_ui()->source_state()==2 && post_pulse_==PostPulse::ready;
                        if(e_.saved_input && display_->menu_varied && display_->title_ready && !e_.post.title_presented)
                            isle::private_capture::write_frame(proof_root_/"canonical-saved-title-frame.ppm",frame.rgba);
                    }
                }
                if (menu_probe_ && menu_view.post) {
                    display_->menu_argument=static_cast<std::int32_t>(menu_view.entry->argument);
                    display_->menu_digest=digest(frame.rgba);
                    display_->menu_varied=varied(frame.rgba,0,0,320,240);
                }
                if(course_probe_ && scene_>=scene_count && !menu_view.post && !e_.course_api_completed) {
                    display_->native_course=e_.requested_course;
                    display_->menu_digest=digest(frame.rgba);
                    display_->menu_varied=varied(frame.rgba,0,0,320,240);
                }
                if(!e_.rainbow_retry.requested && display_->capture>=0 &&
                    !e_.captured[static_cast<std::size_t>(display_->capture)])
                    isle::private_capture::write_frame(root_/"proof"/captures[static_cast<std::size_t>(display_->capture)],frame.rgba);
                if(display_->course_capture>=0 && !e_.course.captured[static_cast<std::size_t>(display_->course_capture)])
                    isle::private_capture::write_frame(root_/"proof"/course_captures[static_cast<std::size_t>(display_->course_capture)],frame.rgba);
                if(display_->post_capture>=0 && !e_.post.captured[static_cast<std::size_t>(display_->post_capture)])
                    isle::private_capture::write_frame(proof_root_/post_captures[static_cast<std::size_t>(display_->post_capture)],frame.rgba);
                if(display_->oak_ready && !e_.post.oak_presented)
                    isle::private_capture::write_frame(proof_root_/"canonical-returned-oak-frame.ppm",frame.rgba);
                require(timeline_.host.queue_present(frame.rgba,frame.screen_offsets),timeline_.host.message());
            } else ++e_.declined_frames;
            const bool native_failure_frame=e_.native_fail_live && !e_.frame_hold &&
                application_.view().rainbow && e_.course_frames>=151 && e_.course_presentations>=151 &&
                varied(frame.rgba,0,0,320,240);
            const bool retry_hold=retry_gameplay && retry.entry[1].serial==last_entry_ &&
                retry.entry[1].presented && frame.ordinal>retry.entry[1].presented && !e_.frame_hold;
            if (native_failure_frame || retry_hold || (scene_==4 && !e_.frame_hold && e_.updates[4]>=16 && e_.beach_camera_changes &&
                (e_.captured[5] || (display_ && display_->capture==5)) && varied(frame.rgba,0,0,320,240))) {
                holding_frame_=true;held_frame_ordinal_=frame.ordinal;held_digest_=digest(frame.rgba);
                held_ordinal_=timeline_.progress.ordinal();held_audio_=timeline_.audio.session().accepted_frames();held_stats_=clock_.stats();
                if(native_failure_frame)e_.native_failure_entry=last_entry_;
                if(retry_hold)retry.held_frame=frame.ordinal;
            }
        }
        if (holding_frame_) {
            const auto& retry=e_.rainbow_retry;
            const auto same_retry_owner=[&](const app::RuntimeView& active) {
                return active.rainbow && active.entry && active.entry->serial==retry.entry[1].serial &&
                    active.rainbow->status()==isle::rainbow::LifecycleStatus::running &&
                    active.rainbow->actors_source().phase==ISLE_RAINBOW_ACTOR_ACTIVE &&
                    !active.rainbow->result() && retry.retirements==1;
            };
            const auto active=application_.view();
            require(frame.ordinal==held_frame_ordinal_ && clock_.stats().updates==held_stats_.updates &&
                clock_.stats().submissions==held_stats_.submissions && clock_.stats().terminals==held_stats_.terminals &&
                clock_.buffered_retraces()<=4 && !application_.stopped() &&
                (e_.native_fail_live?(active.rainbow && active.entry &&
                    active.entry->serial==e_.native_failure_entry):
                    retry.requested?same_retry_owner(active):bool(active.beach)),
                "unreleased genuine course frame allowed Source/GTL progress or premature native/Photo retirement");
            // Display progress can run inside Runtime. Only the outer consumer
            // iteration may pump the held Retry frame after the stop request.
            if (timeline_.progress.ordinal()-held_ordinal_<8 || timeline_.audio.session().accepted_frames()==held_audio_ ||
                (retry.requested?!from_run:!e_.native_fail_live && !e_.captured[5])) return;
            require(digest(frame.rgba)==held_digest_,"actual held completed pixels changed before caller release");
            e_.frame_hold=true;e_.frame_hold_ticks=timeline_.progress.ordinal()-held_ordinal_;
            e_.frame_hold_audio=timeline_.audio.session().accepted_frames()-held_audio_;
            if(e_.native_fail_live) {
                // Arm inside display service, but fail only from run() after
                // that returning callback closes. The real Runtime retains
                // this frame through the subsequent consumer cancellation.
                e_.native_failure_triggered=true;
                return;
            }
            if (e_.mode==Mode::ingress || retry.requested) {
                application_.request_stop();
                require(application_.pump(Timeline::raw(tick)) && !application_.stopped() && application_.scene_active() &&
                    application_.completed_frame().ordinal==held_frame_ordinal_,
                    "actual stop bypassed the caller's retained completed GPU/Photo frame");
                if(retry.requested)
                    require(same_retry_owner(application_.view()) &&
                        clock_.stats().updates==held_stats_.updates &&
                        clock_.stats().submissions==held_stats_.submissions &&
                        clock_.stats().terminals==held_stats_.terminals &&
                        digest(application_.completed_frame().rgba)==held_digest_,
                        "stop while held changed the second Rainbow owner, result, pixels or GTL ledger");
                e_.stop_while_held=true;stop_requested_=true;
            }
            holding_frame_=false;
        }
        require(application_.release_completed()==ISLE_GAME_OK,application_.message());
        ++e_.released_frames;
        require(!application_.completed_frame(),"Runtime retained completed frame access after actual caller release");
        if(e_.mode==Mode::beach_magikarp_local_copy && e_.frame_hold && !e_.magikarp_copy.attempted) {
            const auto* beach=application_.view().beach;
            require(beach,"local-copy regression lost the real Beach Lifecycle");
            exercise_magikarp_local_copy(*beach,e_.magikarp_copy);
            application_.request_stop();
            stop_requested_=true;
        }
    }
    void present() {
        if (!timeline_.host.presentation_pending()) return;
        require(bool(display_),"copied presentation lost its original scene/capture tag");
        const auto result=timeline_.host.try_present();
        require(result!=g::Present::failed,timeline_.host.message());
        if (result==g::Present::completed) {
            if (display_->scene<scene_count) ++e_.presentations[display_->scene];
            else if (display_->scene<scene_count+2) ++e_.post.presentations[display_->scene-scene_count];
            if(display_->batch_mark>=0) {
                require(display_->entry_serial==e_.post.serial[0] &&
                    static_cast<std::size_t>(display_->batch_mark)<photo_batch_.count(),
                    "actual batch mark presentation crossed its Camera/roll epoch");
                photo_batch_.items()[static_cast<std::size_t>(display_->batch_mark)].mark_presented=true;
            }
            if(e_.post.oak_serial && display_->entry_serial==e_.post.oak_serial) {
                ++e_.post.oak_presentations;
                if(display_->oak_ready && !e_.post.oak_presented) {
                    e_.post.oak_presented=true;stop_requested_=e_.returned_oak_cancel;
                    std::cout<<"returned_oak_surface_ready serial="<<e_.post.oak_serial
                        <<" frame="<<display_->frame<<" updates="<<e_.post.oak_updates<<std::endl;
                }
            }
            if(e_.post.credits_serial && display_->entry_serial==e_.post.credits_serial) {
                ++e_.post.credits_presentations;
                if(display_->menu_varied && !e_.post.credits_visible) {
                    e_.post.credits_visible=true;
                    std::cout<<"saved_credits_surface_ready serial="<<e_.post.credits_serial
                        <<" frame="<<display_->frame<<std::endl;
                }
            }
            if(e_.post.title_serial && display_->entry_serial==e_.post.title_serial) {
                ++e_.post.title_presentations;
                e_.post.title_picture|=display_->menu_varied;
                if(display_->menu_varied && display_->title_ready && !e_.post.title_presented) {
                    e_.post.title_presented=true;stop_requested_=!continuous_campaign(e_) || campaign_route_finished();
                    std::cout<<"continuation_title_surface_ready serial="<<e_.post.title_serial
                        <<" frame="<<display_->frame<<std::endl;
                }
            }
            if (menu_mode(e_.mode) && display_->scene>=scene_count) ++e_.menu_presentations;
            if (menu_probe_ && display_->menu_argument)
                menu_probe_->presented(display_->menu_argument,display_->frame,display_->menu_digest,display_->menu_varied);
            if(display_->rainbow_gameplay) {
                auto& retry=e_.rainbow_retry;
                auto& entry=retry.entry[display_->entry_serial==retry.entry[1].serial?1:0];
                require(display_->entry_serial==entry.serial,"Rainbow gameplay presentation lost its entry serial");
                if(!entry.presented) entry.presented=display_->frame;
            }
            if(course_probe_ && display_->native_course>=0) {
                ++e_.course_presentations;
                course_probe_->presented(display_->native_course,display_->frame,display_->menu_digest,display_->menu_varied);
            }
            if (display_->capture>=0) {
                const auto capture=static_cast<std::size_t>(display_->capture);
                e_.captured[capture]=true;
            }
            if (display_->course_capture>=0) {
                const auto capture=static_cast<std::size_t>(display_->course_capture);
                e_.course.captured[capture]=true;
            }
            if (display_->post_capture>=0) {
                const auto capture=static_cast<std::size_t>(display_->post_capture);
                if (!e_.post.captured[capture]) {
                    e_.post.captured[capture]=true;
                    const auto source=capture<2?0u:1u;
                    e_.post.capture_frame[capture]=display_->frame;
                    e_.post.capture_presentation[capture]=e_.post.presentations[source];
                    if (capture==0) e_.post.intro_presented=true;
                    if (capture==2) {
                        require(e_.post.assessment_progress==1,
                            "selected-photo presentation lacks its observed actual bitmap provenance");
                        e_.post.assessment_progress=2;
                    }
                }
            }
            display_.reset();
        }
    }
};
int run(const std::filesystem::path& rom,const std::filesystem::path& root,Mode mode,std::int32_t requestedCourse,
        bool emptyCourse,bool returnedOakCancel,bool campaignFirstUnlock,isle::private_course::CaptureGoal captureGoal,
        bool fullCampaign,bool campaignRetained,bool nativeFailLive,bool campaignEmpty,
        const std::filesystem::path& inputProfile,bool resumeOne,bool resumeRiver,bool resumeVolcano,
        std::int32_t resumeExplicitCourse,bool volcanoMusicOnly,bool rainbowRetryStop) {
    for (const auto* name:{"SDL_AUDIO_DRIVER","SDL_AUDIODRIVER"}) {
        const char* value=std::getenv(name);
        require(value && std::string_view(value)=="dummy","private consumer requires both explicit SDL dummy audio variables");
    }
    require(root.is_absolute() && std::filesystem::is_directory(root) && !std::filesystem::is_symlink(root) && std::filesystem::is_empty(root),
        "NEW_OWNED_ROOT must be an existing empty absolute nonsymlink private directory");
    require(std::filesystem::create_directory(root/"host") && std::filesystem::create_directory(root/"profile") &&
        std::filesystem::create_directory(root/"proof"),"private Runtime child directories must be newly owned, never reused");
    Evidence evidence;
    evidence.mode=mode;
    evidence.requested_course=requestedCourse;
    evidence.empty_course=emptyCourse;
    evidence.returned_oak_cancel=returnedOakCancel;
    evidence.campaign_first_unlock=campaignFirstUnlock;
    evidence.full_campaign=fullCampaign;
    evidence.campaign_retained=campaignRetained;
    evidence.campaign_empty=campaignEmpty;
    evidence.native_fail_live=nativeFailLive;
    evidence.rainbow_retry.requested=rainbowRetryStop;
    evidence.volcano_music_only=volcanoMusicOnly;
    evidence.capture_goal=captureGoal;
    evidence.resume_river=resumeRiver;evidence.resume_volcano=resumeVolcano;
    evidence.resume_explicit_course=resumeExplicitCourse;
    std::optional<isle::private_campaign::SavedProfileInput> saved_input;
    if(!inputProfile.empty()) {
        saved_input.emplace(isle::private_campaign::SavedProfileInput::prepare(inputProfile,root/"profile"));
        evidence.saved_input=&*saved_input;evidence.resume_one=resumeOne;
    }
    try {
    if (mode==Mode::course) write_course_contract(root);
    std::string failure;
    const auto snapshot=isle::rom::read_snapshot(rom);
    auto hydrated=isle::menu::hydrate(snapshot);
    require(bool(hydrated),"actual complete startup catalog hydration failed");
    // Check real persisted-config precedence, as in startup_runtime_rom_smoke.
    {
        std::ofstream config(root/"host"/"35mmIsle.json");
        config << "{\"Window\":{\"Backend\":{\"Id\":123456},\"Width\":640,\"Height\":480}}\n";
        require(bool(config),"owned Host renderer-precedence config write failed");
    }
    g::Config options;options.data_directory=root/"host";options.input=g::InputMode::diagnostic_disabled;
    auto platform=g::Host::create(std::move(options));
    require(bool(platform),platform.message.data());
    auto& host=*platform.host;
    auto audio_owner=isle::game_audio::Driver::create(snapshot,host.audio_output());
    require(bool(audio_owner),audio_owner.message.data());
    auto& audio=*audio_owner.driver;
    SoftwareController controller;
    in::Service input;
    Timeline timeline{host,input,audio,controller};
    {
    isle::game::State state(root/"profile");
    try {
        require(SDL_GL_GetCurrentContext()!=nullptr,"actual required OpenGL override was lost during CVar reload");
        require(std::string_view(host.audio_info().driver.data())=="dummy" && host.audio_info().source.freq==32006 &&
            host.audio_info().source.channels==2 && host.audio_info().source.format==SDL_AUDIO_S16,
            "actual checked SDL output is not explicit dummy native S16 stereo at the source rate");
        const auto disabled=host.acquire_input();
        require(disabled.completed && disabled.controller_bits==0 &&
            std::all_of(disabled.ports.begin(),disabled.ports.end(),[](const auto& port) {
                return port.connection==in::Connection::absent && port.identity==0 && port.error==0 &&
                    port.buttons==0 && port.stick_x==0 && port.stick_y==0;
            }),"diagnostic-disabled Host invented physical/controller/accessory metadata");
        evidence.disabled_metadata=true;
        require(input.start(controller.sample())==in::Error::none,"explicitly owned software Input Service start failed");
        require(input.snapshot().controller_count==1 && input.snapshot().ports[0].identity==controller.sample()[0].identity &&
            input.snapshot().indices[0]==0,"owned software identity did not enter actual Input Service metadata");
        exercise_cold_stop(snapshot,*hydrated.catalog,state,input,controller,timeline,root,evidence);
        h::GtlClock clock({1,1,2,true,0});
        std::unique_ptr<app::Runtime> application;
        try {
            auto made=app::Runtime::create(snapshot,*hydrated.catalog,state,input,audio.session(),clock,
                {true,&evidence,observe_retirement});
            require(bool(made),made.message.data());
            application=std::move(made.runtime);
            Scenario scenario(*application,clock,input,controller,state,timeline,root,evidence,snapshot);
            scenario.run();
        } catch (const std::exception& error) { remember_failure(failure,error.what()); }
          catch (...) { remember_failure(failure,"unknown actual Runtime scenario failure"); }
        close_application(application,clock,input,controller,timeline,root,evidence,failure);
        require(!application,"closed actual Runtime still owns its Manager or native scenes");
    } catch (const std::exception& error) { remember_failure(failure,error.what()); }
      catch (...) { remember_failure(failure,"unknown actual Runtime setup failure"); }
    }
    // No Runtime, Manager, native scene, graphics or Photo owner remains before
    // the real Input cancellation and independent Audio stop/stream drain.
    if (input.running()) {
        const auto stopped=input.stop();
        evidence.input_stopped=stopped.error==in::Error::none && !input.running() && !input.pending_read() && !input.pending_update();
        if (!evidence.input_stopped) remember_failure(failure,"actual Input Service shutdown failed");
        if (std::any_of(stopped.cancelled.begin(),stopped.cancelled.end(),[](const auto& token){return bool(token);}))
            remember_failure(failure,"actual application shutdown left an unacknowledged Input publication");
    }
    if (!host.cancel_present()) remember_failure(failure,host.message());
    if (host.error()==g::Error::none && audio.error()==isle::game_audio::DriverError::none && audio.stop()) {
        timeline.progress.set_deadline(Time::now()+std::chrono::seconds(90),
            "actual SDL/native Audio stop/drain deadline or failure");
        while (!timeline.progress.deadline_expired()) {
            (void)timeline.advance(false);
            if (host.error()!=g::Error::none) break;
            const auto drain=audio.poll_drain();
            if (drain==isle::game_audio::Drain::failed) break;
            if (drain==isle::game_audio::Drain::drained) {evidence.audio_drained=true;break;}
            (void)timeline.progress.idle();
        }
    }
    if (!evidence.audio_drained) {
        const auto* diagnostic=audio.message()[0]?audio.message():host.message();
        remember_failure(failure,diagnostic[0]?diagnostic:"actual SDL/native Audio stop/drain deadline or failure");
    }
    evidence.accepted_pcm=audio.session().accepted_frames();
    evidence.audio_retired=audio.retire();
    if (!evidence.audio_retired) remember_failure(failure,audio.message());
    const auto closed=host.shutdown();
    evidence.host_released=!closed.failed && closed.owners_released &&
        closed.audio==isle::audio::SdlAudioOutput::CloseDisposition::stream_drained;
    if (!evidence.host_released) remember_failure(failure,"actual Host/Audio/GUI/worker owners did not retire after observed stream drain");
    if (!evidence.input_stopped || evidence.accepted_pcm==0 || evidence.submissions!=evidence.terminals ||
        evidence.released_frames!=evidence.submissions || evidence.read_requests!=evidence.read_completions)
        remember_failure(failure,"actual final frame/input/Audio ownership ledger did not balance");
    if(evidence.rainbow_retry.requested && failure.empty() &&
        (evidence.rainbow_retry.retirements!=1 || !evidence.rainbow_retry.detached ||
         !evidence.native_retired || evidence.close_runtime_error!=ISLE_GAME_OK || evidence.close_clock_failed ||
         !evidence.input_stopped || !evidence.audio_drained || !evidence.audio_retired || !evidence.host_released))
        remember_failure(failure,"Rainbow held STOPPED requires complete owner retirement without a second Entry result");
    if(evidence.volcano_music_only && failure.empty() &&
        (!evidence.volcano_music_cancel || !evidence.native_retired || !evidence.input_stopped ||
         !evidence.audio_drained || !evidence.audio_retired || !evidence.host_released))
        remember_failure(failure,"focused Volcano proof requires complete Game/Input/RSP/SDL/Host retirement");
    if(post_course_mode(evidence) && !evidence.returned_oak_cancel && failure.empty()) {
        try {
            require(evidence.post.oak_saved && bool(evidence.post.committed),"actual durable save snapshot missing");
            auto reopened=isle::save::GameSession::open(root/"profile",0);
            require(reopened && reopened.state==isle::save::GameLoadState::ready,
                "actual closed-profile cold reopen did not load an existing ready save");
            const auto actual=reopened.session.snapshot();
            require(actual && actual.value.generation()==evidence.post.save_generation,
                "actual cold reopened generation differs from Source Oak save acknowledgment");
            const auto expected_bytes=evidence.post.committed.image().bytes(),actual_bytes=actual.value.image().bytes();
            require(std::equal(expected_bytes.begin(),expected_bytes.end(),actual_bytes.begin(),actual_bytes.end()),
                "actual cold reopened canonical profile differs from the acknowledged Source save");
            observe_apple_gear(evidence,actual.value,4);
            if(evidence.resume_river) {
                int flags=0;
                for(unsigned flag=0;flag<3;++flag) {
                    const auto value=actual.value.player_flag(flag);
                    require(bool(value),"River cold gear observation unavailable");
                    if(value.value)flags|=1<<flag;
                }
                evidence.river_gear_flags[2]=flags;
                require(flags==1 &&
                    evidence.river_objective!=isle::private_campaign::RiverPhotoObjective::none &&
                    evidence.river_report_stages==15 && evidence.river_source_score>0 &&
                    evidence.river_capture_digest,
                    "River whole-profile exact cold reopen lacks positive frozen objective or Apple-only isolation");
            }
            if(evidence.capture_goal==isle::private_course::CaptureGoal::apple_evolution)
                require(std::all_of(evidence.apple_gear_flags.begin(),evidence.apple_gear_flags.end(),
                    [](int flags){return flags==1;}),
                    "native2-apple exact cold reopen lacks all five canonical Apple-only gear boundaries");
            evidence.post.cold_profile=true;
        } catch(const std::exception& error) {remember_failure(failure,error.what());}
    }
    if(evidence.campaign_retained && failure.empty()) {
        evidence.retained_qualified=evidence.retained_save_verified && evidence.campaign_trips==2 &&
            evidence.post.cold_profile && evidence.native_retired && evidence.input_stopped &&
            evidence.audio_drained && evidence.host_released;
        if(!evidence.retained_qualified)
            remember_failure(failure,"bounded retained qualification lacks exact cold reopen or complete physical-owner teardown");
    }
    if(evidence.campaign_empty && failure.empty()) {
        evidence.empty_qualified=evidence.empty_save_verified && evidence.campaign_trips==1 &&
            evidence.post.natural_empty && evidence.post.empty_reports_unchanged &&
            evidence.post.cold_profile && evidence.native_retired && evidence.input_stopped &&
            evidence.audio_drained && evidence.host_released;
        if(!evidence.empty_qualified)
            remember_failure(failure,"authored empty-flow isolation lacks exact cold reopen or complete physical-owner teardown");
    }
    if (mode==Mode::course && failure.empty()) {
        if (!evidence.post.returned || !evidence.course.post_scene_verified || !evidence.native_retired ||
            !evidence.audio_drained || !evidence.host_released)
            remember_failure(failure,"completed course requires original Camera9 Photo15 Oak return and real teardown");
        else evidence.course.qualified=true;
    }
    if(saved_input) {
        try {saved_input->verify_source_unchanged();evidence.source_unchanged=true;}
        catch(const std::exception& error) {
            evidence.source_failure=error.what();remember_failure(failure,error.what());
        }
    }
    write_report(root,evidence,failure);
    if (!failure.empty()) {std::cerr << "private actual application integration: " << failure << '\n';return 1;}
    if(mode==Mode::beach_magikarp_local_copy) {
        std::cout<<"private_native_Beach_local_definition_Actor129_model_Owner_current_block_postcopy=passed"
            <<" real_native_GPU_Input_Audio_Host_retirement=passed"
            <<" fixture=NOT_gameplay_NOT_qualification"
            <<" private_report=proof/application-runtime-report.txt\n";
        return 0;
    }
    if(evidence.rainbow_retry.requested) {
        const auto& retry=evidence.rainbow_retry;
        std::cout<<"native6-retry-stop=passed first_Rainbow_result=6 first_serial="<<retry.entry[0].serial
            <<" stopped_serial="<<retry.entry[1].serial<<" held_frame="<<retry.held_frame
            <<" held_retraces="<<evidence.frame_hold_ticks<<" held_PCM_frames="<<evidence.frame_hold_audio
            <<" private_report=proof/application-runtime-report.txt\n";
        return 0;
    }
    if(evidence.volcano_music_only) {
        std::cout<<"native2-music=passed Volcano_armed_without_song_registered6_Player_restored6=passed"
            <<" restored_update="<<evidence.volcano_restored_update
            <<" accepted_frames_after_synthesis="<<evidence.volcano_pcm_after_synthesis
            <<" Game_Input_RSP_SDL_Host_retired=passed natural_course_post_course_Save_completion=not_claimed"
            <<" private_report=proof/application-runtime-report.txt\n";
        return 0;
    }
    if(mode==Mode::native_course) {
        if(evidence.resume_river)
            std::cout<<"actual_loaded_external_natural_Apple_only_River3_required_species"
                <<static_cast<int>(evidence.river_objective)
                <<"_positive_exact_Report_Save_Title_cold=passed course=";
        else std::cout<<(evidence.saved_input?(evidence.resume_one?
            "actual_loaded_preserved_input_one_new_ride_Title11_notice2_Oak11_Save_Title_exact_cold_NOT_fresh_NOT_full_campaign=passed course=":
            "actual_loaded_preserved_input_campaign_rewards_signs_Mew_credits_Save_Title_exact_cold_NOT_fresh=passed course="):
            evidence.full_campaign?"actual_unseeded_one_profile_rewards_six_signs_Mew_Source_credits_Save_Title_cold=passed course=":
            evidence.campaign_retained?"actual_unseeded_two_Beach_default_OLD_retained_Report_Save_Title_exact_cold=passed course=":
            evidence.campaign_empty?"actual_authored_River_optional_empty_course13_Oak_Source_Save_unchanged_Reports_Title8_exact_cold_NOT_full_campaign=passed course=":
            evidence.empty_course?"actual_original_Source_natural_empty_course_and_Manager_Oak13=passed course=":
            evidence.returned_oak_cancel?"actual_course_Photo15_returned_Oak_mid_print_cancel=passed course=":
            evidence.capture_goal==isle::private_course::CaptureGoal::lapras_photographs?
                "actual_unseeded_no_item_Lapras_late131_positive_Report_Save_Title8_exact_cold_first_unlock=passed course=":
            evidence.campaign_first_unlock?"actual_unseeded_six_Report_unlock_Save_Title8_cold_profile=passed course=":
            evidence.capture_goal==isle::private_course::CaptureGoal::apple_evolution?
                "actual_authored_Apple_only_course2_Source_scored5_6_Photo15_Oak_Save_Title8_exact_cold=passed course=":
            "actual_course_Photo15_Oak_Save_Source_Title8_and_cold_profile=passed course=");
        std::cout<<evidence.requested_course
            <<" actual_updates="<<evidence.course_updates<<" course_frames="<<evidence.course_frames
            <<" course_LUS_presentations="<<evidence.course_presentations
            <<" canonical_submissions="<<evidence.submissions<<" actual_terminals="<<evidence.terminals
            <<" accepted_dummy_PCM_frames="<<evidence.accepted_pcm<<std::endl;
        return 0;
    }
    if (menu_mode(mode)) {
        std::cout << "actual_original_Manager_authored_save_menu_routes=passed"
            << " qualified_mask=" << evidence.menu_qualified << " target_mask=" << menu_target(mode)
            << " canonical_submissions=" << evidence.submissions << " actual_terminals=" << evidence.terminals
            << " API_inputs=AUTHORED_NOT_gameplay_captures full_game_Windows_parity=not_claimed\n";
        return 0;
    }
    if (mode==Mode::course) {
        std::cout << "completed_original_Beach_Camera9_Photo15_Oak_Save_Source_Title8_and_cold_profile=passed"
            << " private_report=proof/application-runtime-report.txt full_game_hardware_parity=not_claimed\n";
        return 0;
    }
    std::cout << "actual_application_runtime=passed original_Manager_Boot_Title_Name_Oak_Beach=passed"
        << " cold_stop_before_first_pump=passed real_Input_GTL_backpressure=passed real_completed_frame_hold_stop=passed"
        << " canonical_submissions=" << evidence.submissions << " actual_terminals=" << evidence.terminals
        << " accepted_dummy_PCM_frames=" << evidence.accepted_pcm
        << " private_report=proof/application-runtime-report.txt full_game_hardware_parity=not_claimed\n";
    return 0;
    } catch(const std::exception& error) {
        if(saved_input) {
            try {saved_input->verify_source_unchanged();}
            catch(const std::exception& source_error) {
                throw std::runtime_error(std::string(error.what())+
                    "; source nonmutation check also failed: "+source_error.what());
            }
        }
        throw;
    } catch(...) {
        if(saved_input) {
            try {saved_input->verify_source_unchanged();}
            catch(const std::exception& source_error) {
                throw std::runtime_error(std::string("unknown diagnostic failure; source nonmutation check also failed: ")+
                    source_error.what());
            }
        }
        throw;
    }
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
#else
int main(int argc,char** argv) {
#endif
    try {
        require(argc==3 || argc==4 || argc==5 || argc==6,
            "expected PRIVATE_ROM NEW_OWNED_ROOT [ingress|course|beach-magikarp-local-copy|campaign|replay-stop|campaign-retained|campaign-first-unlock|campaign-lapras|native3-empty-campaign|native0..native6[-oak-cancel]|native2-apple|native2-music|native6-fail-live|native6-retry-stop|native1-event|native3-event|native5-event|native0..native5-sign|native5-empty|menus|credits17|credits18|credits19] or PRIVATE_ROM NEW_OWNED_ROOT campaign-resume[-one|-river|-volcano] INPUT_PROFILE_DIRECTORY; only campaign-resume-one accepts optional final COURSE digit 0..6 (existing empty absolute nonsymlink private directory)");
#ifdef _WIN32
        if (argc == 4 && std::wstring_view(argv[3]) == L"campaign")
#else
        if (argc == 4 && std::string_view(argv[3]) == "campaign")
#endif
            return isle::native_public_campaign::run(std::filesystem::path(argv[1]),std::filesystem::path(argv[2]));
#ifdef _WIN32
        if (argc == 4 && std::wstring_view(argv[3]) == L"replay-stop")
#else
        if (argc == 4 && std::string_view(argv[3]) == "replay-stop")
#endif
            return isle::native_public_campaign::run_preview_stop(std::filesystem::path(argv[1]),std::filesystem::path(argv[2]));
        Mode mode=Mode::ingress;
        std::int32_t requestedCourse=0;
        bool emptyCourse=false;
        bool returnedOakCancel=false;
        bool campaignFirstUnlock=false;
        bool fullCampaign=false;
        bool campaignRetained=false;
        bool campaignEmpty=false;
        bool nativeFailLive=false;
        bool rainbowRetryStop=false;
        bool volcanoMusicOnly=false;
        bool resumeOne=false;
        bool resumeRiver=false;
        bool resumeVolcano=false;
        std::int32_t resumeExplicitCourse=-1;
        std::filesystem::path inputProfile;
        auto captureGoal=isle::private_course::CaptureGoal::photographs;
        if (argc>=4) {
            const auto name=std::filesystem::path(argv[3]).generic_string();
            const bool native=name.size()==7 && name.compare(0,6,"native")==0 && name[6]>='0' && name[6]<='6';
            const bool resume=name=="campaign-resume" || name=="campaign-resume-one" ||
                name=="campaign-resume-river" || name=="campaign-resume-volcano";
            require(name=="campaign-resume-one"?(argc==5 || argc==6):resume?argc==5:argc==4,
                "saved-input modes require INPUT_PROFILE_DIRECTORY; only campaign-resume-one accepts optional final COURSE digit 0..6; all other modes reject extra arguments");
            if(resume) {
                resumeRiver=name=="campaign-resume-river";resumeVolcano=name=="campaign-resume-volcano";
                inputProfile=std::filesystem::path(argv[4]);resumeOne=name=="campaign-resume-one" || resumeRiver || resumeVolcano;
                require(!inputProfile.empty(),"saved campaign input profile directory must not be empty");
                if(argc==6) {
                    const auto* course=argv[5];
                    require(course[0]>='0' && course[0]<='6' && course[1]==0,
                        "campaign-resume-one COURSE must be exactly one digit 0..6");
                    resumeExplicitCourse=course[0]-'0';
                }
            }
            emptyCourse=name=="native5-empty";
            returnedOakCancel=name.size()==18 && name.compare(0,6,"native")==0 && name[6]>='0' &&
                name[6]<='6' && name.compare(7,11,"-oak-cancel")==0;
            campaignFirstUnlock=name=="campaign-first-unlock" || name=="campaign-lapras";
            fullCampaign=resume && !resumeOne;
            campaignRetained=name=="campaign-retained";
            campaignEmpty=name=="native3-empty-campaign";
            nativeFailLive=name=="native6-fail-live";
            rainbowRetryStop=name=="native6-retry-stop";
            const bool event=name=="native1-event" || name=="native3-event" || name=="native5-event";
            const bool sign=name.size()==12 && name.compare(0,6,"native")==0 && name[6]>='0' &&
                name[6]<='5' && name.compare(7,5,"-sign")==0;
            const bool apple=name=="native2-apple";
            volcanoMusicOnly=name=="native2-music";
            if(event)captureGoal=isle::private_course::CaptureGoal::progression;
            else if(sign)captureGoal=isle::private_course::CaptureGoal::sign;
            else if(apple)captureGoal=isle::private_course::CaptureGoal::apple_evolution;
            else if(name=="campaign-lapras")captureGoal=isle::private_course::CaptureGoal::lapras_photographs;
            require(native || event || sign || apple || volcanoMusicOnly || emptyCourse || returnedOakCancel ||
                nativeFailLive || rainbowRetryStop || campaignFirstUnlock || fullCampaign || campaignRetained || campaignEmpty || resume ||
                name=="ingress" || name=="course" || name=="beach-magikarp-local-copy" || name=="menus" ||
                name=="credits17" || name=="credits18" || name=="credits19","unknown actual Runtime qualification/regression mode");
            if(native || event || sign || apple || volcanoMusicOnly || emptyCourse || returnedOakCancel ||
                nativeFailLive || rainbowRetryStop || campaignEmpty) {
                mode=Mode::native_course;requestedCourse=emptyCourse?5:name[6]-'0';
            }
            else if(campaignFirstUnlock || fullCampaign || campaignRetained || resume)mode=Mode::native_course;
            else if (name=="course") mode=Mode::course;
            else if (name=="beach-magikarp-local-copy") mode=Mode::beach_magikarp_local_copy;
            else if (name=="menus") mode=Mode::menus;
            else if (name=="credits17") mode=Mode::credits17;
            else if (name=="credits18") mode=Mode::credits18;
            else if (name=="credits19") mode=Mode::credits19;
        }
        return run(std::filesystem::path(argv[1]),std::filesystem::path(argv[2]),mode,requestedCourse,emptyCourse,
            returnedOakCancel,campaignFirstUnlock,captureGoal,fullCampaign,campaignRetained,nativeFailLive,campaignEmpty,
            inputProfile,resumeOne,resumeRiver,resumeVolcano,resumeExplicitCourse,volcanoMusicOnly,rainbowRetryStop);
    } catch (const std::exception& error) {
        std::cerr << "private actual application integration: " << error.what() << '\n';return 1;
    } catch (...) {
        std::cerr << "private actual application integration: unknown setup/artifact failure\n";return 1;
    }
}
