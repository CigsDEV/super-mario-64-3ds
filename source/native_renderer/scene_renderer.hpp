#pragma once
#include "native_model.hpp"
#include "scene_frame.hpp"
#include "model_catalog.hpp"
#include "image_catalog.hpp"
#include "native_images.hpp"
#include "screen_compositor.hpp"
#include "canvas_catalog.hpp"
#include "affine_image.hpp"
#include <cstdio>

namespace sm64ds::render {
// BUILD159: the 2DS family has no parallax screen and no slider, so its slider
// register is not trusted and the stereo pair stays off there. An unknown
// model keeps the slider (every other console has the screen).
inline float stereo_slider() noexcept {
    static const bool capable=[]() noexcept {
        u8 model=CFG_MODEL_3DS;bool known=false;
        if(R_SUCCEEDED(cfguInit())){known=R_SUCCEEDED(CFGU_GetSystemModel(&model));cfguExit();}
        const bool stereo=!known||(model!=CFG_MODEL_2DS&&model!=CFG_MODEL_N2DSXL);
        // One line per run: the exact model is what a bug report needs.
        std::printf("Native stereo: systemModel=%d stereo=%u\n",known?int(model):-1,unsigned(stereo));
        return stereo;
    }();
    return capable?osGet3DSliderState():0.f;
}
// Render-thread resource/target owner. Its input is an immutable native scene;
// there are no original game types, addresses or graphics instruction buffers.
class SceneRenderer {
public:
    struct Metrics {std::uint64_t frames=0,refused=0,loads=0,evictions=0,load_ticks=0;
        std::uint64_t batch_frames=0,batch_fallbacks=0,batch_prepare_ticks=0;
        std::uint64_t load_failures=0;
        std::uint32_t failed_bank=0;
        Error load_error=Error::none;
        std::uint64_t image_source_reads=0,image_source_hits=0;
        std::size_t image_source_bytes=0,source_peak_bytes=0,composition_bytes=0,composition_peak_bytes=0;};
    Error init(ModelCatalog,const char* bank_directory,const void* shader,std::size_t shader_bytes,
               std::size_t budget,bool timings=false,bool prefer_affine=true,ImageCatalog images={},CanvasCatalog canvases={},bool antialias=false) noexcept;
    // Startup look-ahead: queue catalog identities, then load under the next
    // render-owner fence after pinning the visible scene. Ordinary LRU/budget
    // rules still apply; a speculative failure never discards the live frame.
    Error preload_model(std::uint32_t file_id) noexcept;
    Error preload_model_images(std::uint32_t file_id) noexcept;
    Error preload_image_bank(std::uint32_t bank_id) noexcept;
    Error preload_canvas(std::uint32_t bank_id) noexcept;
    // BUILD140: runs the queued look-ahead now, outside any frame, for `scene`
    // (adopted). Only while no render job runs (boot, or worker drained).
    Error warm(std::uint64_t scene) noexcept;
    // Matrices already include the selected LCD's aspect/orientation. The
    // renderer never rescales/transforms static vertices on the CPU.
    Error draw(const SceneView& scene) noexcept {return draw(scene,scene.scene_screen);}
    Error draw(const SceneView&,Screen output) noexcept;
    // BUILD134: the exact second image of an interpolated pair, built while
    // the GPU draws the first one (Citro3DBackend::begin_overlapped) and
    // shown on the following LCD refresh (fence) or as soon as it is drawn.
    bool second_available() noexcept {return !gfxIs3D()&&stereo_slider()<=0.f&&backend_.overlap_available();}
    bool second_tail() const noexcept {return backend_.second_tail();}
    void clear_second_tail() noexcept {backend_.clear_second_tail();}
    Error draw_second(const SceneView&,Screen output,bool fence,int raised_priority,int normal_priority) noexcept;
    struct InterfacePublication {InterfaceImage image{};std::uint32_t revision=0;std::uint8_t opacity=255;};
    // Two borrowed publications, uploaded inside the scene's single GPU frame.
    // A null image hides that channel. Caller retains both leases until return.
    Error draw(const SceneView&,Screen,const std::array<InterfacePublication,2>&) noexcept;
    // Synchronous presentation-side UI leases. Caller acknowledges borrowed
    // pixels only after success; no borrowed pointer survives this function.
    // Hidden channels need no GPU work; unchanged revisions need no scan/fence.
    Error interface_image(unsigned channel,std::uint32_t revision,const InterfaceImage&) noexcept;
    void hide_interface(unsigned channel) noexcept;
    // PLAYABLE MODE (temporary; NOT original-scene acceptance). Lenient draws
    // skip unsupported pixel policies and occurrences whose resources fail.
    void set_lenient(bool value) noexcept {lenient_=value;}
    void set_pace(bool value) noexcept {pace_=value;}
    void set_late_pace(bool value) noexcept {backend_.set_late_fence(value);}
    // BUILD176 (New 3DS): see Citro3DBackend::set_early_kick.
    void set_early_kick(bool value) noexcept {backend_.set_early_kick(value);}
    // BUILD176: the next image draws and presents only the 3D screen; the
    // other LCD keeps the previous image of the same update (the exact image
    // of a 60 FPS pair on the New 3DS, like the Old's overlapped one).
    void set_three_only(bool value) noexcept {three_only_=value;}
    void set_lock_priority(int raised) noexcept {backend_.set_lock_priority(raised);}
    void screen_tone(int top,int bottom) noexcept {screen_tone_={top,bottom};}
    void geometry_tone(int amount) noexcept {geometry_tone_=amount;}
    // Wait until all queued GPU work has completed (diagnostic captures).
    Error finish() noexcept {if(!ready_)return Error::invalid_phase;auto e=backend_.begin(false);if(e!=Error::none)return e;return backend_.end();}
    std::uint64_t skipped_occurrences() const noexcept {return skipped_total_;}
    // Temporary 2D bridge for engines without native 2D producers. Pointers
    // are 256x192 AARRGGBB frames borrowed until the next draw() returns.
    // back: under 3D, front: over 3D (both on the 3D screen); other: the
    // non-3D screen. Null hides a plane. geometry=false hides native 3D.
    // BUILD165: the top HUD's sprites as quads over an OBJ cell atlas
    // (ds2d_hud.hpp), drawn into both 2x planes in place of back/front: the
    // back plane is the backdrop with the sprites, the front the sprites.
    // Atlas pixels change only by appended cells or a new epoch (generation
    // counts both); objects_serial changes with the quads.
    struct BridgeHud {
        const AffineObject* objects=nullptr;unsigned count=0;
        const std::uint32_t* atlas=nullptr;unsigned atlas_width=0,atlas_height=0,atlas_epoch=0;
        std::uint64_t atlas_generation=0,objects_serial=0;
        std::uint32_t backdrop=0xff000000u;
        // Rows (multiple of 8) holding every cell of this epoch, and the
        // tallest cell: within an epoch cells are appended at or below the
        // last shelf, which starts at most atlas_slack rows above the rows
        // an earlier upload covered (upload_hud sends only the rows below).
        unsigned atlas_rows=0,atlas_slack=0;
    };
    struct Bridge2D {const std::uint32_t* back=nullptr;const std::uint32_t* front=nullptr;const std::uint32_t* other=nullptr;
        const AffineImage* other_affine=nullptr;
        const BridgeHud* hud=nullptr; // BUILD165: with back and front null
        bool geometry=true;int brightness_three=0,brightness_other=0; // -16 black..16 white
        bool back_dirty=true,front_dirty=true,other_dirty=true; // false: reuse uploaded texture
        // BUILD160: 8-row bands of back/front that may differ from the last
        // uploaded image (bit n = rows 8n..8n+7); bands outside are not compared.
        std::uint32_t back_bands=~0u,front_bands=~0u;
        const std::uint32_t* sky=nullptr;bool sky_dirty=true;
        bool extend_back=false,extend_other=false,extend_front=false; // edge columns uniform per row: fill 400-wide bars
        bool front_rides=false; // BUILD181: front text lies on back-plane content: same stereo depth as the back plane
        ScreenClip geometry_tone_clip{};
        std::int8_t geometry_tone=0;
    };
    void bridge_2d(const Bridge2D& value) noexcept {bridge_=value;bridge_active_=true;}
    void clear_bridge_2d() noexcept {bridge_={};bridge_active_=false;}
    // BUILD160: plane k (0 back, 1 front) of the bridge was uploaded completely by the last draw.
    bool bridge_plane_uploaded(unsigned k) const noexcept {return k<bridge_uploaded_.size()&&bridge_uploaded_[k];}
    // BUILD165: the back plane has its GPU target and the front plane is not
    // on the CPU path: a BridgeHud can be drawn (decided at the next draw).
    bool bridge_hud_ready() const noexcept {return bridge_path_[0]==BridgePath::gpu&&bridge_texture_[0]&&bridge_path_[1]!=BridgePath::cpu;}
    // BUILD165: the last draw with a BridgeHud showed it (false: refused,
    // the top planes were hidden for that image).
    bool bridge_hud_drawn() const noexcept {return hud_drawn_;}
    struct InterfaceMetrics {std::uint64_t publications=0,uploads=0,reuses=0,scan_pixels=0,upload_bytes=0,upload_ticks=0;};
    const InterfaceMetrics& interface_metrics() const noexcept {return interface_metrics_;}
    Error shutdown() noexcept;
    // Diagnostic completed-target readback only, outside normal frame work.
    // Destination is caller-owned linear memory, exactly400*240*3 RGB8 bytes
    // in the portrait BGR layout used by the display transfer.
    // Completed geometry only, resampled to the original 256x192 canvas.
    Error capture_geometry(Screen,std::uint32_t* argb,std::size_t pixels) noexcept;
    Error capture_rgb8(void* destination,std::size_t bytes) noexcept;
    Error capture_rgb8(Screen,void* destination,std::size_t bytes) noexcept;
    const Metrics& metrics() const noexcept {return metrics_;}
    const Statistics& backend_metrics() const noexcept {return backend_.stats();}
    // BUILD131 test-mode dump: see Citro3DBackend::arm_frame_capture.
    void arm_frame_capture(std::uint32_t* words,std::size_t word_capacity,Citro3DBackend::DrawRecord* draws,std::size_t draw_capacity) noexcept {
        backend_.arm_frame_capture(words,word_capacity,draws,draw_capacity);}
    void disarm_frame_capture() noexcept {backend_.disarm_frame_capture();}
    const Citro3DBackend::FrameCapture& frame_capture() const noexcept {return backend_.frame_capture();}
    std::size_t describe_textures(Citro3DBackend::TextureInfo* out,std::size_t capacity) const noexcept {return backend_.describe_textures(out,capacity);}
    Citro3DBackend::MeshTotals describe_meshes() const noexcept {return backend_.describe_meshes();}
    std::size_t output_vram_bytes() const noexcept {return compositor_.metrics().output_vram_bytes;}
    // Last draw's wall ticks per stage: validate, wait, resources, dynamic,
    // preflight, plan, geometry, compose, finish (zero after an early refusal).
    const std::array<std::uint32_t,9>& stage_ticks() const noexcept {return stage_ticks_;}
    // BUILD164: inside validate, the lighting palette check; inside preflight,
    // model validation, 2D planes and map, shadow volumes (last draw).
    const std::array<std::uint32_t,4>& detail_ticks() const noexcept {return detail_ticks_;}
private:
    std::array<std::uint32_t,9> stage_ticks_{};
    std::array<std::uint32_t,4> detail_ticks_{};
    void record_load_failure(std::uint32_t,Error) noexcept;
    struct Resident {
        NativeModel model;const ModelBindings* binding=nullptr;std::uint64_t used=0;
        std::array<std::uint32_t,4> required_images{};
        bool pinned=false,required_geometry=false;
    };
    std::array<Resident,64> resident_{};
    struct ImageResident {
        NativeImages images;
        const ImageBankBinding* binding=nullptr;
        std::uint64_t used=0;
        std::array<bool,ImageBank::max_images> required{};
        bool pinned=false;
    };
    std::array<ImageResident,8> image_resident_{};
    // One immutable, validated source bank; bounded independently of GPU LRU.
    // Extending an animated/menu bank must not reread its whole file per image.
    void* image_source_=nullptr;
    const ImageBankBinding* image_source_binding_=nullptr;
    ImageBank image_source_bank_{};
    bool load_trace_=false;
    unsigned trace_frames_=0;
    struct CanvasResident {
        NativeModel model;const CanvasBinding* binding=nullptr;std::uint64_t used=0;bool pinned=false;
    };
    std::array<CanvasResident,8> canvas_resident_{};
    Citro3DBackend backend_;
    ModelCatalog catalog_;
    ImageCatalog images_;
    CanvasCatalog canvases_;
    C3D_RenderTarget* target_=nullptr;
    Texture scene_surface_{};
    unsigned scene_scale_=1; // horizontal 2x supersampling; interface stays at LCD resolution
    ScreenCompositor compositor_;
    char directory_[192]{};
    std::uint64_t scene_=0,serial_=0;
    bool ready_=false,timings_=false,have_scene_=false,c3d_owned_=false;
    bool completed_target_=false;
    Metrics metrics_{};
    enum class PreloadKind {model,model_images,image_bank,canvas};
    struct Preload {std::uint32_t id;PreloadKind kind;};
    std::array<Preload,16> preload_{}; // the title warm-up queues 13
    unsigned preload_count_=0;
    Error queue_preload(std::uint32_t,PreloadKind) noexcept;
    void run_preloads() noexcept;
    struct InterfaceResident {Texture texture{};InterfaceCrop crop{};std::uint32_t revision=0;bool visible=false;std::uint8_t opacity=255;};
    std::array<InterfaceResident,2> interface_{};
    InterfaceMetrics interface_metrics_{};
    bool lenient_=false,bridge_active_=false,pace_=true;
    Bridge2D bridge_{};
    std::array<int,2> screen_tone_{};
    int geometry_tone_=0;
    // 2D bridge planes, sampled linearly at the LCD's 1.25x from a nearest 2x
    // copy (bridge_texture_, 512x512). The top screen's engine-A planes (0, 1)
    // get it from the GPU, as the bottom map does: the CPU tiles the plane
    // once (bridge_base_, 256x256) and a VRAM render target is expanded. The
    // CPU writing the 2x copy itself cost four times the bytes to tile, flush
    // and fetch from FCRAM. Render targets must live in VRAM (6 MiB, shared
    // with the scene and the map), so a plane keeps the CPU 2x path when no
    // room is left after the map's reserve.
    enum class BridgePath:std::uint8_t{undecided,gpu,cpu};
    std::array<Texture,4> bridge_texture_{},bridge_base_{};
    std::array<BridgePath,4> bridge_path_{};
    std::array<bool,4> bridge_expand_{},bridge_surface_ready_{};
    std::array<bool,4> bridge_uploaded_{};
    // Pixels last published to bridge_base_[0..3] and map_foreground_
    // (256x192 words each, lazily allocated): band-delta uploads.
    std::uint32_t* frame_shadow_[6]{}; // BUILD141: [5] = the map's behind plane
    // BUILD134: a shadow holds published pixels only after a complete upload
    // wrote it. One allocated later than its texture (an earlier malloc
    // failed) was compared as it came from malloc: a band equal to that
    // garbage was never uploaded.
    bool frame_shadow_valid_[6]{};
    Error upload_plane(unsigned index,const std::uint32_t* argb,Texture&,bool sharp,bool* changed=nullptr,std::uint32_t candidates=~0u) noexcept;
    Texture map_raster_{},map_surface_{},map_sharp_{},map_foreground_{};
    // BUILD141: the map's GPU text layers (raster identity and key last
    // uploaded) and the plane of OBJs behind them.
    std::array<Texture,3> map_layer_{};std::array<const void*,3> map_layer_identity_{};std::array<std::uint64_t,3> map_layer_key_{};
    Texture map_behind_{};unsigned map_layerless_=0;std::uint64_t map_uploaded_serial_=0;
    Mesh map_quad_{};
    // BUILD164: the OBJ atlas the map's sprite quads sample (ds2d::ObjCellAtlas
    // pixels, uploaded when their generation changes).
    Texture map_atlas_{};std::uint64_t map_atlas_generation_=0;
    // BUILD165: the top HUD's atlas, and what bridge_texture_[0..1] show
    // when hud_drawn_ (a CPU expand of either plane clears it).
    Texture hud_atlas_{};std::uint64_t hud_atlas_generation_=0;
    const std::uint32_t* hud_atlas_pixels_=nullptr;unsigned hud_atlas_epoch_=0,hud_atlas_height_=0,hud_atlas_rows_=0;
    bool hud_drawn_=false,hud_upload_failed_=false;
    unsigned hud_drawn_count_=0;std::uint64_t hud_drawn_serial_=0,hud_drawn_generation_=0;std::uint32_t hud_drawn_backdrop_=0;
    // Fog experiment: the PICA table of the last fog seen, rebuilt on change.
    DsFog fog_source_{};FogDepth fog_depth_{};std::array<float,256> fog_table_{};bool fog_table_valid_=false;
    Mesh shadow_stream_{};          // every shadow volume of the image, as quads
    Vertex* shadow_vertices_=nullptr; // their view-space vertices (lazily allocated)
    std::size_t shadow_vertex_count_=0;
    const void* map_identity_=nullptr;
    // BUILD164: the PPU's other buffer of the same raster generation, and its size.
    const void* map_identity_other_=nullptr;unsigned map_raster_width_=0,map_raster_height_=0;
    std::uint64_t map_generation_=0;
    // BUILD129: base and OBJ bands of the foreground last published to
    // map_foreground_ (its shadow). Valid only after a successful upload.
    bool map_hint_valid_=false;
    const void* map_hint_base_=nullptr;
    std::uint64_t map_hint_generation_=0;
    std::uint32_t map_hint_bands_=~0u;
    // BUILD129: map_sharp_ still shows the last drawn map when nothing it
    // samples changed since (raster, foreground, affine, backdrop, wrap):
    // its two passes are skipped. map_dirty_ is set by any changing upload.
    bool map_drawn_=false,map_dirty_=true;
    AffineImage map_drawn_image_{};
    Error initialize_map_surfaces() noexcept;
    bool release_bridge_target() noexcept; // BUILD142: a HUD plane's VRAM for the map
    Error initialize_bridge_surfaces() noexcept;
    Error ensure_screen_quad() noexcept;
    Error upload_shadows(const SceneView&) noexcept;
    Error draw_shadows(const SceneView&) noexcept;
    Error expand_bridge_planes() noexcept;
    Error upload_hud(const BridgeHud&) noexcept;
    Error draw_hud(const BridgeHud&) noexcept;
    Error upload_map(const AffineImage&) noexcept;
    Error draw_map(const AffineImage&) noexcept;
    Error draw_map_passes(const AffineImage&) noexcept;
    Error draw_map_objects(const AffineImage&,bool before) noexcept;
    std::array<bool,1024> skip_{};
    std::uint64_t skipped_total_=0;
    Error compose_bridge(const SceneView&,Screen,const OrderedLayers&) noexcept;
    Error screen_layer(const ImageLayer&,ScreenLayer&) noexcept;
    Mesh quad_stream_{},skin_stream_{};
    // The GPU may still read the first image's skin vertices: the second
    // image writes its own stream.
    Mesh skin_stream_second_{};
    bool map_defer_=true,map_pair_ready_=false; // BUILD181: a pair's second image draws the map
    bool second_=false,second_fence_=false,three_only_=false;int second_raised_=-1,second_normal_=-1;
    NativeBatchPlan batch_plan_;
    DynamicBatchRanges dynamic_ranges_;
    struct BatchCommand {std::uint32_t occurrence=0;std::int32_t part=-1;unsigned span=0;bool batch=false;};
    std::array<BatchCommand,4096> batch_command_{};
    struct Deferred {std::uint32_t occurrence=0;std::int32_t part=-1;};
    std::array<Deferred,4096> deferred_{}; // BUILD165: translucent parts, appended after the opaque ones
    std::size_t batch_commands_=0;
    bool batches_=false,batch_cache_=true;
    bool fused_validation_=false; // BUILD164: this draw validates model parts in prepare_batches
    std::size_t batch_cache_budget() const noexcept;
    std::size_t quad_capacity_=0;
    ScreenLayer* layers_=nullptr;
    std::size_t layer_capacity_=0;
    Resident* find(std::uint32_t file_id) noexcept;
    // BUILD134: find() runs four or five times per occurrence, each a walk
    // over 64 residents and their bindings. Last slot found per identity; a
    // hit is checked against the slot and a miss walks as before.
    std::array<std::uint8_t,64> find_hint_{};
    bool cuts_=false; // perf_switch.hpp, sampled at init
    UvDomain quad_domain_{}; // of this image's quads, from the frame boundary
    ImageResident* find_images(std::uint32_t bank_id) noexcept;
    CanvasResident* find_canvas(std::uint32_t bank_id) noexcept;
    bool evict() noexcept;
    Error prepare(const SceneView&) noexcept;
    Error require_image(std::uint32_t bank,std::uint16_t image) noexcept;
    Error layer_storage(std::size_t) noexcept;
    Error compose(const SceneView&,Screen,const OrderedLayers&) noexcept;
    Error load(Resident&,const ModelBindings&) noexcept;
    Error load(ImageResident&,const ImageBankBinding&) noexcept;
    Error load(CanvasResident&,const CanvasBinding&) noexcept;
    Error upload_interface(unsigned,std::uint32_t,const InterfaceImage&) noexcept;
    Error draw_frame(const SceneView&,Screen,const std::array<InterfacePublication,2>*) noexcept;
    bool prepare_batches(const SceneView&) noexcept;
    Error draw_occurrence(const SceneView&,std::size_t,int part=-1,int pass=-1) noexcept;
    // BUILD168 stereo (appended, like the other BUILD168 fields): pixels per
    // eye at infinite depth and full slider (12 px between the eyes, the
    // comfortable range other 3DS games use); the share of the scene surface
    // drawn this image (supersampling is off in 3D); the LCD shift of 2D
    // layers under the 3D layer for the eye being composed.
    static constexpr float kStereoPixels=6.f;
    float geometry_v_scale_=1.f,back_shift_=0.f;
    // BUILD169/172 adaptive convergence (draw_frame): the zero-parallax plane
    // sits at kStereoNearShare of the nearest surface the previous image drew;
    // once that surface recedes the plane follows at kStereoRelax per image.
    // stereo_near_w_ 0 = not measured yet (the camera rule is used).
    static constexpr float kStereoNearShare=.9f,kStereoRelax=.1f;
    float nearest_depth_w(float a,float b) const noexcept;
    float stereo_near_w_=0.f,stereo_measured_w_=0.f,stereo_depth_a_=0.f,stereo_depth_b_=0.f;
    std::uint32_t stereo_sample_ticks_=0;
    std::uint64_t stereo_frames_=0;
    bool stereo_depth_ready_=false;
    // BUILD183 (appended): content changes of the other-LCD plane (texture 2),
    // part of the lower canvas description the compositor keeps.
    std::uint64_t other_generation_=0;
    // BUILD185 (appended): passes drawn into map_sharp_ (the GPU lower map).
    std::uint64_t map_draws_=0;
};
}
