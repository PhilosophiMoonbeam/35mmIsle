// Explicit private-ROM cold residency and constructor admission; never CTest/default discovery.
#include "graphics_task.hpp"
#include "menu_resources.hpp"
#include "scene_graphics.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <vector>
namespace {
void require(bool condition,const char* message) { if(!condition) throw std::runtime_error(message); }

void cold_inputs(const isle::rom::Snapshot& snapshot,const isle::menu::Catalog& catalog) {
    namespace wire=isle::graphics;
    constexpr auto logo=isle::menu::Scene::logo;
    constexpr std::uint32_t main_address=0x400,bss_begin=0x45670,bss_end=0x9a8c0,boot_address=0x287000;
    constexpr std::uint32_t guard=0x6c31a57eu,stale=0xd43ae91bu;
    const auto canonical=snapshot.canonical();
    require(isle::rom::digest_hex(snapshot.identity())=="edc7c49cc568c045fe48be0d18011c30f393cbaf",
            "cold input provider is not the exact normalized US image");
    // Independent GAME ranges; compare native words via the canonical reader,
    // not by repacking the bytes with the production RAM writer.
    const isle::rom::GuestView main{0x80000400,0x1000,canonical.subspan(0x1000,0x46270-0x1000)};
    const isle::rom::GuestView boot{0,0xb70,canonical.subspan(0xb70,0x100)};
    const auto setup=catalog.setup(logo).wire;
    require(setup.rom_offset==0xaa0af0 && setup.bytes.size()==0x8c &&
            setup.bytes.data()==canonical.data()+0xaa0af0,
            "resolved logo setup does not borrow its exact canonical view");

    const auto& bank=catalog.bank(logo);
    const auto bank_bytes=std::as_bytes(std::span(*bank.owner));
    const auto* sprite=catalog.sprite(logo,0x802bc0c0).view();
    require(sprite && sprite->bitmap && sprite->nbitmaps>0,"resolved logo has no native bitmaps");
    const auto bitmaps=std::span(sprite->bitmap,static_cast<std::size_t>(sprite->nbitmaps));
    const auto texture=std::ranges::find_if(bitmaps,[](const auto& bitmap) {
        return bitmap.buf && bitmap.byte_count;
    });
    require(texture!=bitmaps.end(),"resolved logo has no native pixel payload");
    const auto bank_ptr=reinterpret_cast<std::uintptr_t>(bank_bytes.data());
    const auto pixels_ptr=reinterpret_cast<std::uintptr_t>(texture->buf);
    require(pixels_ptr>=bank_ptr && pixels_ptr-bank_ptr<bank_bytes.size() &&
            texture->byte_count<=bank_bytes.size()-(pixels_ptr-bank_ptr),
            "resolved logo pixels do not belong to the immutable VPK bank");
    const auto fingerprint=[&] {
        std::uint64_t hash=14695981039346656037ull;
        for (const auto view:{main.bytes,boot.bytes,setup.bytes,bank_bytes})
            for (const auto byte:view) hash=(hash^std::to_integer<std::uint8_t>(byte))*1099511628211ull;
        return hash;
    };
    const auto before=fingerprint();

    std::vector<std::uint32_t> storage(0x800000/4,guard);
    const auto ram=std::span(storage);
    constexpr bool wide_native_pointers=sizeof(std::uintptr_t)>sizeof(std::uint32_t);
    if constexpr (wide_native_pointers)
        require(reinterpret_cast<std::uintptr_t>(ram.data())>UINT32_MAX &&
                reinterpret_cast<std::uintptr_t>(setup.bytes.data())>UINT32_MAX &&
                bank_ptr>UINT32_MAX && pixels_ptr>UINT32_MAX,
                "cold input case requires real host pointers above the 32-bit address space");

    const auto filled_with=[](std::span<const std::uint32_t> words,std::uint32_t value) {
        return std::ranges::all_of(words,[=](auto word) { return word==value; });
    };
    // An otherwise well-formed boot reservation still cannot overlap BSS.
    bool rejected=false;
    try { wire::install_cold_inputs(ram,snapshot,bss_end-0x10); }
    catch (const std::runtime_error&) { rejected=true; }
    require(rejected && filled_with(ram,guard),"invalid boot collision changed owned RAM or was admitted");

    const auto image_ram=ram.subspan(main_address/4,main.bytes.size()/4);
    const auto bss_ram=ram.subspan(bss_begin/4,(bss_end-bss_begin)/4);
    const auto boot_ram=ram.subspan(boot_address/4,boot.bytes.size()/4);
    const auto compare=[](std::span<const std::uint32_t> words,isle::rom::GuestView view,const char* message) {
        for (std::size_t i=0;i<words.size();++i) require(words[i]==view.u32(4*i),message);
    };
    const auto restore=[&] {
        wire::validate_cold_inputs(ram,snapshot,canonical.data(),boot_address);
        wire::install_cold_inputs(ram,snapshot,boot_address);
        compare(image_ram,main,"cold installation did not restore the exact GAME main image");
        compare(boot_ram,boot,"cold installation did not restore the exact RSP boot image");
        require(filled_with(bss_ram,0),"cold installation did not clear the entire GAME BSS");
        const auto boot_end=boot_address/4+boot_ram.size();
        require(filled_with(ram.first(main_address/4),guard) &&
                filled_with(ram.subspan(bss_end/4,(boot_address-bss_end)/4),guard) &&
                filled_with(ram.subspan(boot_end),guard),"cold installation wrote outside its owned ranges");
        require(fingerprint()==before,"cold installation modified the immutable ROM or Catalog bank");
    };
    restore();
    for (const auto range:{image_ram,bss_ram,boot_ram}) std::ranges::fill(range,stale);
    restore();
    // A second explicit application proves storage restoration, not a Manager
    // overlay-load event or generation-driven reset.
    std::cout<<"cold_graphics_inputs=exact_main_boot_reload BSS=cleared invalid_boot_collision=unchanged "
               "ROM_catalog_views=immutable native_addresses="
             <<(wide_native_pointers?"above_4GiB":"not_claimed")<<" manager_overlay_generation=not_claimed\n";
}

void run(const char* filename) {
    auto snapshot=isle::rom::read_snapshot(filename);
    auto resources=isle::menu::hydrate(snapshot);
    require(bool(resources),"actual Catalog hydration failed");
    cold_inputs(snapshot,*resources.catalog);
    namespace graphics=isle::scene::graphics;
    std::array<graphics::Config,6> conflicts{};
    for(auto& config:conflicts) config.require_cpu=true;
    // Each candidate must be a legal independent core plan, but it aliases
    // actual startup producer, framebuffer or fixed source closure storage.
    conflicts[0].memory.commands.address=0x110000;
    conflicts[1].memory.workspace.address=0x110000;
    conflicts[2].memory.output.address=0x110000;
    conflicts[3].memory.depth=0x110000;
    conflicts[4].memory.commands={0xaec40,0x540}; // Actual fixed fade source, outside cold BSS.
    conflicts[5].memory.depth=0x3b5000; // Real startup framebuffer cannot also be depth.
    for(std::size_t index=0;index<conflicts.size();++index) {
        auto rejected=graphics::Frame::create(*resources.catalog,snapshot,conflicts[index]);
        if(rejected) {
            require(rejected.frame->retire()&&rejected.frame->quiescent(),"misadmitted layout failed actual executor retirement");
            std::cerr<<"accepted_conflicting_startup_core_kind="<<index<<'\n';
            throw std::runtime_error("startup core storage overlapped its real producer arena");
        }
        require(rejected.error==graphics::Error::invalid&&!rejected.frame,
                "startup overlap failed for an unrelated reason rather than invalid layout admission");
        auto independent=graphics::Frame::create(snapshot,conflicts[index]);
        require(bool(independent),independent.message.data());
        require(independent.frame->retire()&&independent.frame->quiescent(),
                "startup restriction rejected or damaged an independent generic core plan");
    }
    std::cout<<"startup_core_producer_overlap_rejection=passed generic_independent_core=preserved GPU_frames_Original_Windows11=not_claimed\n";
}
}
int main(int argc,char** argv) {
    try { require(argc==2,"usage: scene-layout-rom-smoke PRIVATE_ROM"); run(argv[1]); return EXIT_SUCCESS; }
    catch(const std::exception& error) { std::cerr<<"scene-layout-rom-smoke: "<<error.what()<<'\n'; return EXIT_FAILURE; }
}
