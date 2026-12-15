#include "brush_library.h"
#include "stb_image.h"

static u32 g_brush_pattern_serial;

static constexpr u32 BRUSH_LIBRARY_MAGIC = 0x4c52424d; // MBRL
static constexpr u32 BRUSH_LIBRARY_VERSION = 7;
static constexpr size_t BRUSH_PATTERN_MAX_BYTES = 64 * 1024 * 1024;
static constexpr size_t BRUSH_PATTERN_MAX_COUNT = 1024;
static_assert(sizeof(BrushPreset) == 84, "Legacy preset layout changed");

static constexpr size_t MAX_USER_SPKLS = 4096;

const std::vector<NamedSpeckleMap>&
app_speckle_maps()
{
    static const auto defaults = [] {
        std::vector<NamedSpeckleMap> maps;
        auto add = [&](const char* name, const u8* data, size_t size) {
            NamedSpeckleMap entry = {};
            snprintf(entry.name, sizeof(entry.name), "%s", name);
            if ( speckle_map_parse(data, size, &entry.map) ) { maps.push_back(entry); }
        };
        add("bristle.spkl", g_pattern_bristle_spkl, sizeof(g_pattern_bristle_spkl));
        add("four-circles.spkl", g_pattern_four_circles_spkl, sizeof(g_pattern_four_circles_spkl));
        return maps;
    }();
    return defaults;
}

int
brush_library_add_map(BrushLibrary* library, const NamedSpeckleMap& entry)
{
    if ( !speckle_map_valid(entry.map) ) { return -1; }
    auto& maps = library->user_maps;
    for ( size_t i = 0; i < maps.size(); ++i ) {
        if ( speckle_map_equal(maps[i].map, entry.map) ) { return (int)i; }
    }
    if ( maps.size() >= MAX_USER_SPKLS ) { return -1; }
    maps.push_back(entry);
    return (int)maps.size() - 1;
}

static bool
brush_library_read_presets(FILE* file, std::vector<NamedBrushPreset>* presets)
{
    u32 record_size = 0;
    u32 count = 0;
    if ( fread(&record_size, sizeof(record_size), 1, file) != 1 || record_size != sizeof(BrushPreset)
         || fread(&count, sizeof(count), 1, file) != 1 || count > MAX_BRUSH_PRESETS ) {
        return false;
    }

    presets->resize(count);
    for (BrushPreset& preset : *presets) {
        if ( fread(&preset, sizeof(preset), 1, file) != 1
             || (preset.kind != BrushEnum_PEN && preset.kind != BrushEnum_ERASER)
             || preset.shape < 0 || preset.shape >= BrushShape_COUNT
             || !isfinite(preset.alpha) || !isfinite(preset.hardness)
             || !isfinite(preset.pressure_opacity_min) || !isfinite(preset.pressure_size_min)
             || !isfinite(preset.shape_aspect) || !isfinite(preset.shape_angle) ) {
            return false;
        }
        preset.name[sizeof(preset.name) - 1] = 0;
    }
    return true;
}

static bool
brush_library_read(FILE* file, BrushLibrary* library, u32* version = nullptr)
{
    u32 header[2] = {};
    u32 count = 0;
    if ( fread(header, sizeof(u32), array_count(header), file) != array_count(header)
         || header[0] != BRUSH_LIBRARY_MAGIC || (header[1] < 1 || header[1] > BRUSH_LIBRARY_VERSION)
         || !brush_library_read_presets(file, &library->presets)
         || fread(&count, sizeof(count), 1, file) != 1 || count > BRUSH_PATTERN_MAX_COUNT ) {
        return false;
    }

    size_t remaining = BRUSH_PATTERN_MAX_BYTES;
    for (u32 i = 0; i < count; ++i) {
        BrushPattern pattern = {};
        u32 dimensions[2] = {};
        if ( fread(pattern.name, sizeof(pattern.name), 1, file) != 1
             || fread(dimensions, sizeof(u32), 2, file) != 2 ) { return false; }
        pattern.name[sizeof(pattern.name) - 1] = 0;
        pattern.width = dimensions[0];
        pattern.height = dimensions[1];
        const size_t size = bitmap_tip_size(pattern.width, pattern.height);
        if ( !size || size > remaining ) { return false; }
        remaining -= size;
        pattern.coverage.resize(size);
        if ( fread(pattern.coverage.data(), 1, size, file) != size ) { return false; }
        pattern.serial = ++g_brush_pattern_serial;
        library->patterns.push_back(std::move(pattern));
    }
    if ( header[1] >= 2 ) {
        auto read_pattern_index = [&](i32& index) {
            return fread(&index, sizeof(index), 1, file) == 1 && index >= -1 && index <= (i32)count;
        };
        for (NamedBrushPreset& preset : library->presets) {
            if ( !read_pattern_index(preset.bitmap_pattern) ) { return false; }
        }
        for (i32& index : library->bitmap_patterns) {
            if ( !read_pattern_index(index) ) { return false; }
        }
    }
    if ( header[1] >= 3 ) {
        for (NamedBrushPreset& preset : library->presets) {
            if ( fread(&preset.bitmap_spacing, sizeof(f32), 1, file) != 1
                 || !bitmap_spacing_valid(preset.bitmap_spacing) ) { return false; }
        }
        for (f32& spacing : library->bitmap_spacing) {
            if ( fread(&spacing, sizeof(spacing), 1, file) != 1 || !bitmap_spacing_valid(spacing) ) { return false; }
        }
    }
    if ( header[1] >= 4 ) {
        for ( NamedBrushPreset& preset : library->presets ) {
            if ( fread(&preset.corner_radius, sizeof(f32), 1, file) != 1
                 || !(preset.corner_radius >= 0 && preset.corner_radius <= 1) ) { return false; }
        }
        if ( header[1] >= 5 ) {
            if ( !read_speckle_map(file, &library->bristles) ) { return false; }
            for ( NamedBrushPreset& preset : library->presets ) {
                if ( preset.shape == BrushShape_BRISTLE
                     && (preset.kind != BrushEnum_PEN || preset.bitmap_pattern
                         || !read_speckle_map(file, &preset.bristles)) ) { return false; }
            }
        } else {
            for ( const NamedBrushPreset& preset : library->presets ) {
                if ( preset.shape == BrushShape_BRISTLE ) { return false; }
            }
        }
    }
    if ( header[1] >= 6 ) {
        auto read_overlap = [&](bool& overlap) {
            int value = fgetc(file);
            if ( value != 0 && value != 1 ) { return false; }
            overlap = value != 0;
            return true;
        };
        if ( !read_overlap(library->bristle_overlap) ) { return false; }
        for ( NamedBrushPreset& preset : library->presets ) {
            if ( !read_overlap(preset.bristle_overlap) ) { return false; }
        }
    }
    if ( header[1] >= 7 ) {
        u32 n = 0;
        if ( fread(&n, sizeof(n), 1, file) != 1 || n > MAX_USER_SPKLS ) { return false; }
        library->user_maps.resize(n);
        for ( auto& entry : library->user_maps ) {
            if ( fread(entry.name, sizeof(entry.name), 1, file) != 1
                 || !read_speckle_map(file, &entry.map) ) { return false; }
            entry.name[sizeof(entry.name) - 1] = 0;
        }
    } else if ( header[1] >= 5 ) {
        // Older versions retained the active map and presets, without filenames.
        auto recover = [&](const SpeckleMap& map, const char* name) {
            for ( const auto& item : app_speckle_maps() ) {
                if ( speckle_map_equal(map, item.map) ) { return; }
            }
            NamedSpeckleMap entry = {};
            entry.map = map;
            snprintf(entry.name, sizeof(entry.name), "%s", *name ? name : "Imported SPKL");
            brush_library_add_map(library, entry);
        };
        for ( const auto& preset : library->presets ) {
            if ( preset.shape == BrushShape_BRISTLE ) { recover(preset.bristles, preset.name); }
        }
        recover(library->bristles, "Imported SPKL");
    }
    if ( version ) { *version = header[1]; }
    return fgetc(file) == EOF && !ferror(file);
}

static bool
brush_library_write(FILE* file, const BrushLibrary& library)
{
    bool has_rounding = false;
    for ( const NamedBrushPreset& preset : library.presets ) { has_rounding |= preset.corner_radius > 0; }
    bool has_bristles = !speckle_map_equal(library.bristles, DEFAULT_BRISTLES);
    for ( const NamedBrushPreset& preset : library.presets ) { has_bristles |= preset.shape == BrushShape_BRISTLE; }
    bool has_overlap = library.bristle_overlap;
    for ( const NamedBrushPreset& preset : library.presets ) { has_overlap |= preset.bristle_overlap; }
    const u32 format = (has_overlap || has_bristles || !library.user_maps.empty())
                         ? BRUSH_LIBRARY_VERSION : has_rounding ? 4u : 3u;
    const u32 header[] = {BRUSH_LIBRARY_MAGIC, format, sizeof(BrushPreset),
                          (u32)library.presets.size()};
    const u32 count = (u32)library.patterns.size();
    if ( fwrite(header, sizeof(u32), array_count(header), file) != array_count(header) ) { return false; }
    for (const BrushPreset& preset : library.presets) {
        if ( fwrite(&preset, sizeof(preset), 1, file) != 1 ) { return false; }
    }
    if ( fwrite(&count, sizeof(count), 1, file) != 1 ) { return false; }
    for (const BrushPattern& pattern : library.patterns) {
        const u32 dimensions[] = {pattern.width, pattern.height};
        if ( fwrite(pattern.name, sizeof(pattern.name), 1, file) != 1
             || fwrite(dimensions, sizeof(u32), 2, file) != 2
             || fwrite(pattern.coverage.data(), 1, pattern.coverage.size(), file) != pattern.coverage.size() ) {
            return false;
        }
    }
    for (const NamedBrushPreset& preset : library.presets) {
        if ( fwrite(&preset.bitmap_pattern, sizeof(i32), 1, file) != 1 ) { return false; }
    }
    if ( fwrite(library.bitmap_patterns, sizeof(i32), array_count(library.bitmap_patterns), file)
         != array_count(library.bitmap_patterns) ) { return false; }
    for (const NamedBrushPreset& preset : library.presets) {
        if ( fwrite(&preset.bitmap_spacing, sizeof(f32), 1, file) != 1 ) { return false; }
    }
    if ( fwrite(library.bitmap_spacing, sizeof(f32), array_count(library.bitmap_spacing), file)
         != array_count(library.bitmap_spacing) ) { return false; }
    if ( format >= 4 ) {
        for ( const NamedBrushPreset& preset : library.presets ) {
            if ( fwrite(&preset.corner_radius, sizeof(f32), 1, file) != 1 ) { return false; }
        }
        if ( format >= 5 ) {
            if ( !write_speckle_map(file, library.bristles) ) { return false; }
            for ( const NamedBrushPreset& preset : library.presets ) {
                if ( preset.shape == BrushShape_BRISTLE && !write_speckle_map(file, preset.bristles) ) { return false; }
            }
        }
    }
    if ( format >= 6 ) {
        if ( fputc(library.bristle_overlap, file) == EOF ) { return false; }
        for ( const NamedBrushPreset& preset : library.presets ) {
            if ( fputc(preset.bristle_overlap, file) == EOF ) { return false; }
        }
    }
    if ( format >= 7 ) {
        if ( library.user_maps.size() > MAX_USER_SPKLS ) { return false; }
        const u32 n = (u32)library.user_maps.size();
        if ( fwrite(&n, sizeof(n), 1, file) != 1 ) { return false; }
        for ( const auto& entry : library.user_maps ) {
            if ( fwrite(entry.name, sizeof(entry.name), 1, file) != 1
                 || !write_speckle_map(file, entry.map) ) { return false; }
        }
    }
    return true;
}

bool
brush_library_save(const BrushLibrary& library)
{
    if ( !library.writable ) { return false; }

    PATH_CHAR filename[MAX_PATH] = TO_PATH_STR("brush_library.bin");
    PATH_CHAR temporary[MAX_PATH] = {};
    const u64 nonce = SDL_GetPerformanceCounter();
#if defined(_WIN32)
    swprintf(temporary, MAX_PATH, L"brush_library.%llu.tmp", (unsigned long long)nonce);
#else
    snprintf(temporary, MAX_PATH, "brush_library.%llu.tmp", (unsigned long long)nonce);
#endif
    PATH_CHAR temporary_path[MAX_PATH] = {};
    memcpy(temporary_path, temporary, sizeof(temporary));
    platform_fname_at_config(filename, MAX_PATH);
    platform_fname_at_config(temporary_path, MAX_PATH);

    FILE* file = platform_fopen(temporary_path, TO_PATH_STR("wb"));
    if ( !file ) { return false; }
    bool ok = brush_library_write(file, library);
    if ( fclose(file) != 0 ) { ok = false; }
    if ( ok && platform_move_file(temporary_path, filename) ) { return true; }
    platform_delete_file_at_config(temporary, DeleteErrorTolerance_OK_NOT_EXIST);
    return false;
}

static bool
brush_pattern_decode_png(const u8* png, int size, BrushPattern* pattern)
{
    const u8 signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    if ( size < (int)sizeof(signature) || memcmp(png, signature, sizeof(signature)) != 0 ) { return false; }
    int width = 0, height = 0, channels = 0;
    if ( !stbi_info_from_memory(png, size, &width, &height, &channels)
         || !bitmap_tip_size(width, height) ) { return false; }
    // This stb_image version reports the decoded channel count, including PNG transparency.
    u8* pixels = stbi_load_from_memory(png, size, &width, &height, &channels, 0);
    if ( !pixels ) { return false; }
    pattern->width = width;
    pattern->height = height;
    const size_t count = bitmap_tip_size(width, height);
    pattern->coverage.resize(count);

    // Some editors add a fully opaque alpha channel when saving grayscale artwork.
    bool use_alpha = false;
    if ( channels == 2 || channels == 4 ) {
        for (size_t i = 0; i < count; ++i) {
            if ( pixels[channels * i + channels - 1] != 255 ) {
                use_alpha = true;
                break;
            }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        const u8* pixel = pixels + channels * i;
        if ( use_alpha ) {
            pattern->coverage[i] = pixel[channels - 1];
        } else if ( channels >= 3 ) {
            pattern->coverage[i] = (77 * pixel[0] + 150 * pixel[1] + 29 * pixel[2]) >> 8;
        } else {
            pattern->coverage[i] = pixel[0];
        }
    }
    stbi_image_free(pixels);

    return true;
}

static void
brush_library_seed_patterns(BrushLibrary* library)
{
    const struct {
        const char* name;
        const u8* png;
        int size;
    } defaults[] = {
        {"Block", g_pattern_block_png, sizeof(g_pattern_block_png)},
        {"Bristle", g_pattern_bristle_png, sizeof(g_pattern_bristle_png)},
        {"Soft", g_pattern_soft_png, sizeof(g_pattern_soft_png)},
    };

    for (const auto& entry : defaults) {
        BrushPattern pattern = {};
        if ( !brush_pattern_decode_png(entry.png, entry.size, &pattern) ) {
            milton_log("Could not decode built-in brush pattern %s.\n", entry.name);
            continue;
        }
        bool present = false;
        for (const BrushPattern& existing : library->patterns) {
            if ( existing.width == pattern.width && existing.height == pattern.height
                 && existing.coverage == pattern.coverage ) {
                present = true;
                break;
            }
        }
        if ( !present ) {
            snprintf(pattern.name, sizeof(pattern.name), "%s", entry.name);
            if ( !brush_library_add_pattern(library, std::move(pattern)) ) {
                milton_log("Brush library is full. Could not add built-in pattern %s.\n", entry.name);
            }
        }
    }
}

BrushLibrary
brush_library_load()
{
    BrushLibrary library;
    PATH_CHAR filename[MAX_PATH] = TO_PATH_STR("brush_library.bin");
    platform_fname_at_config(filename, MAX_PATH);

    if ( FILE* file = platform_fopen(filename, TO_PATH_STR("rb")) ) {
        u32 version = 0;
        const bool ok = brush_library_read(file, &library, &version);
        fclose(file);
        if ( ok ) {
            if ( version == 1 ) {
                brush_library_seed_patterns(&library);
                if ( !brush_library_save(library) ) { milton_log("Could not upgrade the brush library.\n"); }
            }
            return library;
        }
    } else if ( errno == ENOENT ) {
        PATH_CHAR legacy[MAX_PATH] = TO_PATH_STR("presets.bin");
        platform_fname_at_config(legacy, MAX_PATH);
        if ( FILE* file = platform_fopen(legacy, TO_PATH_STR("rb")) ) {
            const bool ok = brush_library_read_presets(file, &library.presets);
            fclose(file);
            if ( ok ) {
                brush_library_seed_patterns(&library);
                if ( !brush_library_save(library) ) {
                    milton_log("Could not migrate presets.bin to brush_library.bin.\n");
                }
                return library;
            }
        } else if ( errno == ENOENT ) {
            brush_library_seed_patterns(&library);
            return library;
        }
    }

    milton_log("Could not read brush library or legacy presets.\n");
    library = {};
    library.writable = false;
    return library;
}

BrushLibrary&
user_brush_library()
{
    static BrushLibrary library = brush_library_load();
    return library;
}

bool
brush_library_add_pattern(BrushLibrary* library, BrushPattern pattern)
{
    size_t total = pattern.coverage.size();
    for (const BrushPattern& existing : library->patterns) { total += existing.coverage.size(); }
    if ( library->patterns.size() >= BRUSH_PATTERN_MAX_COUNT || total > BRUSH_PATTERN_MAX_BYTES ) { return false; }
    pattern.serial = ++g_brush_pattern_serial;
    library->patterns.push_back(std::move(pattern));
    return true;
}

bool
brush_library_remove_pattern(BrushLibrary* library, i32 pattern)
{
    if ( pattern <= 0 || pattern > (i32)library->patterns.size() ) { return false; }
    auto position = library->patterns.begin() + (pattern - 1);
    BrushPattern removed = std::move(*position);
    library->patterns.erase(position);

    // Keep the remaining references pointing to the same patterns. A deleted pattern
    // leaves its brush in Bitmap mode with no tip selected.
    BrushLibrary previous;
    previous.presets = library->presets;
    memcpy(previous.bitmap_patterns, library->bitmap_patterns, sizeof(previous.bitmap_patterns));
    auto remap = [pattern](i32& index) {
        if ( index == pattern ) { index = -1; }
        else if ( index > pattern ) { --index; }
    };
    for (NamedBrushPreset& preset : library->presets) { remap(preset.bitmap_pattern); }
    for (i32& index : library->bitmap_patterns) { remap(index); }

    if ( brush_library_save(*library) ) { return true; }
    library->patterns.insert(library->patterns.begin() + pattern - 1, std::move(removed));
    library->presets = std::move(previous.presets);
    memcpy(library->bitmap_patterns, previous.bitmap_patterns, sizeof(library->bitmap_patterns));
    return false;
}

static void
brush_asset_name(const PATH_CHAR* path, char (&output)[128])
{
    const PATH_CHAR* basename = path;
    for (const PATH_CHAR* c = path; *c; ++c) {
        if ( *c == '/' || *c == '\\' ) { basename = c + 1; }
    }
#if defined(_WIN32)
    char* name = SDL_iconv_string("UTF-8", "UTF-16LE", (const char*)basename,
                                  (wcslen(basename) + 1) * sizeof(PATH_CHAR));
    snprintf(output, sizeof(output), "%s", name ? name : "Pattern");
    SDL_free(name);
#else
    snprintf(output, sizeof(output), "%s", basename);
#endif
}

bool
brush_library_import_map(const PATH_CHAR* path, NamedSpeckleMap* entry)
{
    if ( !speckle_map_load(path, &entry->map) ) { return false; }
    brush_asset_name(path, entry->name);
    return true;
}

bool
brush_pattern_load_png(const PATH_CHAR* path, BrushPattern* pattern)
{
    FILE* file = platform_fopen(path, TO_PATH_STR("rb"));
    if ( !file ) { return false; }
    long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    if ( length <= 0 || length > 32 * 1024 * 1024 || fseek(file, 0, SEEK_SET) != 0 ) {
        fclose(file);
        return false;
    }
    std::vector<u8> png(length);
    const bool read = fread(png.data(), 1, png.size(), file) == png.size();
    fclose(file);
    if ( !read || !brush_pattern_decode_png(png.data(), (int)png.size(), pattern) ) { return false; }
    brush_asset_name(path, pattern->name);
    return true;
}
