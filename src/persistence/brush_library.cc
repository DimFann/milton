#include "brush_library.h"
static constexpr u32 BRUSH_LIBRARY_MAGIC = 0x4c52424d; // MBRL
static constexpr u32 BRUSH_LIBRARY_VERSION = 8;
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
brush_library_read(FILE* file, BrushLibrary* library)
{
    u32 header[2] = {};
    if ( fread(header, sizeof(u32), array_count(header), file) != array_count(header)
         || header[0] != BRUSH_LIBRARY_MAGIC || (header[1] < 1 || header[1] > BRUSH_LIBRARY_VERSION)
         || !brush_library_read_presets(file, &library->presets) ) {
        return false;
    }

    // Versions 1-7 interleaved preset fields with PNG brush data.
    // Read every parallel array before removing the retired presets.
    std::vector<i32> retired(library->presets.size()+2);
    if (header[1] < 8) {
        u32 count;
        if (fread(&count,sizeof(count),1,file)!=1 || count>1024) return false;
        size_t remaining = 64*1024*1024;
        for (u32 i=0; i<count; ++i) {
            u32 dims[2];
            if (fseek(file,128,SEEK_CUR) || fread(dims,sizeof(u32),2,file)!=2
                || !dims[0] || !dims[1] || dims[0]>2048 || dims[1]>2048) return false;
            size_t bytes = dims[0]*dims[1];
            if (bytes>remaining || !skip_legacy_pixels(file,bytes)) return false;
            remaining -= bytes;
        }
        if (header[1]>=2) for (auto& index : retired)
            if (fread(&index,sizeof(index),1,file)!=1 || index < -1 || index>i32(count)) return false;
        if (header[1]>=3) for (size_t i=0; i<retired.size(); ++i) {
            float spacing;
            if (fread(&spacing,sizeof(spacing),1,file)!=1 || !(spacing>=1 && spacing<=200)) return false;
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
                     && (preset.kind != BrushEnum_PEN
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
    for (size_t i=library->presets.size(); i>0; --i)
        if (retired[i-1]) library->presets.erase(library->presets.begin()+i-1);
    return fgetc(file) == EOF && !ferror(file);
}

static bool
brush_library_write(FILE* file, const BrushLibrary& library)
{
    const u32 format = BRUSH_LIBRARY_VERSION;
    const u32 header[] = {BRUSH_LIBRARY_MAGIC, format, sizeof(BrushPreset),
                          (u32)library.presets.size()};
    if ( fwrite(header, sizeof(u32), array_count(header), file) != array_count(header) ) { return false; }
    for (const BrushPreset& preset : library.presets) {
        if ( fwrite(&preset, sizeof(preset), 1, file) != 1 ) { return false; }
    }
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

BrushLibrary
brush_library_load()
{
    BrushLibrary library;
    PATH_CHAR filename[MAX_PATH] = TO_PATH_STR("brush_library.bin");
    platform_fname_at_config(filename, MAX_PATH);

    if ( FILE* file = platform_fopen(filename, TO_PATH_STR("rb")) ) {
        const bool ok = brush_library_read(file, &library);
        fclose(file);
        if ( ok ) {
            return library;
        }
    } else if ( errno == ENOENT ) {
        PATH_CHAR legacy[MAX_PATH] = TO_PATH_STR("presets.bin");
        platform_fname_at_config(legacy, MAX_PATH);
        if ( FILE* file = platform_fopen(legacy, TO_PATH_STR("rb")) ) {
            const bool ok = brush_library_read_presets(file, &library.presets);
            fclose(file);
            if ( ok ) {
                if ( !brush_library_save(library) ) {
                    milton_log("Could not migrate presets.bin to brush_library.bin.\n");
                }
                return library;
            }
        } else if ( errno == ENOENT ) {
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
