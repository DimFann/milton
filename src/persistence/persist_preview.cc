// The raster is a disposable final footer. Readers without PRV1 support
// stop at its tag after reading all document data.
static constexpr u32 PREVIEW_FOOTER_MAGIC = 0x31565250;
static constexpr int PREVIEW_EDGE = 512;
static constexpr u32 PREVIEW_MAX_BYTES = 1024 * 1024;

static void
preview_downsample(SaveFrame& frame,const u8* pixels)
{
    int w = frame.view.screen_size.w, h = frame.view.screen_size.h;
    int step = max(1, (max(w, h) + PREVIEW_EDGE - 1) / PREVIEW_EDGE);
    frame.size = {(w + step - 1) / step, (h + step - 1) / step};
    frame.pixels = (u8*)malloc(4 * frame.size.w * frame.size.h);
    if ( !frame.pixels ) { return; }
    // Four stratified taps per output pixel keep capture bounded even at 8K.
    for ( int y = 0; y < frame.size.h; ++y ) {
        int y0 = min(h - 1, y * step + step / 4);
        int y1 = min(h - 1, y * step + 3 * step / 4);
        for ( int x = 0; x < frame.size.w; ++x ) {
            int x0 = min(w - 1, x * step + step / 4);
            int x1 = min(w - 1, x * step + 3 * step / 4);
            const u8* a = pixels + 4 * ((size_t)y0 * w + x0);
            const u8* b = pixels + 4 * ((size_t)y1 * w + x0);
            int offset = 4 * (x1 - x0);
            u8* out = frame.pixels + 4 * (y * frame.size.w + x);
            for ( int c = 0; c < 3; ++c ) {
                out[c] = (a[c] + b[c] + a[c + offset] + b[c + offset] + 2) / 4;
            }
            out[3] = 255;
        }
    }
}

static void
milton_prepare_save(Milton* m)
{
    // The editor can continue dragging or playing while the writer runs.
    delete m->save_animation;
    m->save_animation = new AnimationSave;
    snapshot_animation(*m->save_animation,m->canvas);
    // Snapshot the camera and its matching, completed canvas on the UI
    // thread. The save thread never touches renderer-owned pixel storage.
    SaveFrame& frame = m->save_frame;
    const u8* pixels = nullptr;
    bool ready = gpu_preview_source(m, &pixels);
    if ( !ready && !m->working_stroke.num_points && frame.pixels && !memcmp(&frame.view, m->view, sizeof(CanvasView))
         && gpu_open_preview_active(m->renderer) ) { return; }
    free(frame.pixels);
    frame = {};
    frame.view = *m->view;
    frame.pending = !ready;
    if ( !ready ) { return; }

    preview_downsample(frame,pixels);
}

static u32
preview_checksum(const std::vector<u8>& bytes)
{
    u32 hash = 2166136261u;
    for ( u8 byte : bytes ) { hash = (hash ^ byte) * 16777619u; }
    return hash;
}

static bool
write_preview_footer(const SaveFrame& frame, FILE* fd)
{
    if ( !frame.pixels ) { return true; }
    std::vector<u8> bytes;
    auto append = [](void* context, void* data, int count) {
        auto* dst = (std::vector<u8>*)context;
        dst->insert(dst->end(), (u8*)data, (u8*)data + count);
    };
    if ( !tje_encode_with_func(append, &bytes, 2, frame.size.w, frame.size.h, 4, frame.pixels)
         || bytes.empty() || bytes.size() > PREVIEW_MAX_BYTES ) { return true; }
    u32 header[] = {PREVIEW_FOOTER_MAGIC, (u32)bytes.size(), preview_checksum(bytes)};
    return write_data(header, sizeof(header), 1, fd) && write_data(bytes.data(), 1, bytes.size(), fd);
}

static void
read_preview_footer(SaveFrame* frame, FILE* fd)
{
    u32 count, checksum;
    if ( fread(&count, sizeof(count), 1, fd) != 1 || !count || count > PREVIEW_MAX_BYTES
         || fread(&checksum, sizeof(checksum), 1, fd) != 1 ) { return; }
    std::vector<u8> bytes(count);
    if ( fread(bytes.data(), 1, count, fd) != count || preview_checksum(bytes) != checksum
         || count < 2 || bytes[0] != 0xff || bytes[1] != 0xd8 ) { return; }
    int w, h, channels;
    if ( !stbi_info_from_memory(bytes.data(), count, &w, &h, &channels)
         || w <= 0 || h <= 0 || w > PREVIEW_EDGE || h > PREVIEW_EDGE ) { return; }
    frame->pixels = stbi_load_from_memory(bytes.data(), count, &w, &h, &channels, 4);
    if ( frame->pixels ) { frame->size = {w, h}; }
}
