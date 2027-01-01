// SPDX-License-Identifier: GPL-3.0-or-later

#include <stb_image_write.h>
#include "tiny_jpeg.h"

#pragma pack(push, 1)
struct AviMainHeader
{
    u32 microseconds_per_frame;
    u32 max_bytes_per_second;
    u32 padding_granularity;
    u32 flags;
    u32 total_frames;
    u32 initial_frames;
    u32 streams;
    u32 suggested_buffer_size;
    u32 width;
    u32 height;
    u32 reserved[4];
};

struct AviStreamHeader
{
    char type[4];
    char handler[4];
    u32 flags;
    u16 priority;
    u16 language;
    u32 initial_frames;
    u32 scale;
    u32 rate;
    u32 start;
    u32 length;
    u32 suggested_buffer_size;
    i32 quality;
    u32 sample_size;
    i16 frame[4];
};

struct AviBitmapInfoHeader
{
    u32 size;
    i32 width;
    i32 height;
    u16 planes;
    u16 bit_count;
    char compression[4];
    u32 image_size;
    i32 pixels_per_meter_x;
    i32 pixels_per_meter_y;
    u32 colors_used;
    u32 colors_important;
};

struct AviIndexEntry
{
    char id[4];
    u32 flags;
    u32 offset;
    u32 size;
};
#pragma pack(pop)
static_assert(sizeof(AviMainHeader) == 56, "Unexpected AVI main header layout");
static_assert(sizeof(AviStreamHeader) == 56, "Unexpected AVI stream header layout");
static_assert(sizeof(AviBitmapInfoHeader) == 40, "Unexpected AVI bitmap header layout");
static_assert(sizeof(AviIndexEntry) == 16, "Unexpected AVI index layout");

static void
flight_video_write_fourcc(FILE* file, const char* fourcc)
{
    fwrite(fourcc, 1, 4, file);
}

static b32
flight_video_write_u32(FILE* file, u32 value)
{
    return fwrite(&value, sizeof(value), 1, file) == 1;
}

static b32
flight_video_start_chunk(FILE* file, const char* fourcc, u32 size)
{
    flight_video_write_fourcc(file, fourcc);
    return flight_video_write_u32(file, size);
}

static b32
flight_video_finish_list(FILE* file, long size_offset)
{
    const long end = ftell(file);
    if ( end < 0 || fseek(file, size_offset, SEEK_SET) != 0 ) { return false; }
    const u32 size = (u32)(end - size_offset - 4);
    b32 ok = flight_video_write_u32(file, size);
    return ok && fseek(file, end, SEEK_SET) == 0;
}

struct FlightVideoMemoryBuffer
{
    u8* data;
    i64 size;
    i64 capacity;
};

static i32 flight_video_fps(const FlightVideoExport* export_);
static v2i flight_video_resolution(const FlightVideoExport* export_);

static void
flight_video_memory_write(void* context, void* data, int size)
{
    FlightVideoMemoryBuffer* output = (FlightVideoMemoryBuffer*)context;
    i64 required = output->size + size;
    if ( required > output->capacity ) {
        i64 capacity = max((i64)4096, output->capacity);
        while ( capacity < required ) { capacity *= 2; }
        output->data = (u8*)mlt_realloc(output->data, (size_t)capacity, "Flight video JPEG");
        output->capacity = capacity;
    }
    memcpy(output->data + output->size, data, (size_t)size);
    output->size += size;
}

static bool
flight_video_write_avi_header(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    FILE* file = export_->file;
    flight_video_write_fourcc(file, "RIFF");
    flight_video_write_u32(file, 0);
    flight_video_write_fourcc(file, "AVI ");

    flight_video_start_chunk(file, "LIST", 0);
    const long hdrl_size_offset = ftell(file) - 4;
    flight_video_write_fourcc(file, "hdrl");

    AviMainHeader main = {};
    main.microseconds_per_frame = 1000000 / flight_video_fps(export_);
    main.max_bytes_per_second = (u32)export_->width * (u32)export_->height * 3
                              * (u32)flight_video_fps(export_);
    main.padding_granularity = 0;
    main.flags = 0x10 | 0x100;
    main.total_frames = (u32)export_->total_frames;
    main.streams = 1;
    main.suggested_buffer_size = (u32)min(
        (i64)UINT32_MAX, (i64)export_->width * (i64)export_->height * 3);
    main.width = (u32)export_->width;
    main.height = (u32)export_->height;
    flight_video_write_fourcc(file, "avih");
    flight_video_write_u32(file, sizeof(main));
    fwrite(&main, sizeof(main), 1, file);

    flight_video_start_chunk(file, "LIST", 0);
    const long strl_size_offset = ftell(file) - 4;
    flight_video_write_fourcc(file, "strl");

    AviStreamHeader stream = {};
    memcpy(stream.type, "vids", 4);
    memcpy(stream.handler, "MJPG", 4);
    stream.scale = 1;
    stream.rate = (u32)flight_video_fps(export_);
    stream.length = (u32)export_->total_frames;
    stream.suggested_buffer_size = main.suggested_buffer_size;
    stream.quality = -1;
    stream.frame[2] = (i16)export_->width;
    stream.frame[3] = (i16)export_->height;
    flight_video_write_fourcc(file, "strh");
    flight_video_write_u32(file, sizeof(stream));
    fwrite(&stream, sizeof(stream), 1, file);

    AviBitmapInfoHeader bitmap = {};
    bitmap.size = sizeof(bitmap);
    bitmap.width = export_->width;
    bitmap.height = export_->height;
    bitmap.planes = 1;
    bitmap.bit_count = 24;
    memcpy(bitmap.compression, "MJPG", 4);
    flight_video_write_fourcc(file, "strf");
    flight_video_write_u32(file, sizeof(bitmap));
    fwrite(&bitmap, sizeof(bitmap), 1, file);
    if ( !flight_video_finish_list(file, strl_size_offset)
         || !flight_video_finish_list(file, hdrl_size_offset) ) {
        return false;
    }

    flight_video_start_chunk(file, "LIST", 0);
    export_->movi_size_offset = ftell(file) - 4;
    flight_video_write_fourcc(file, "movi");
    export_->movi_data_offset = ftell(file);
    return ferror(file) == 0;
}

static bool
flight_video_sequence_path(FlightVideoExport* export_, i32 frame, PATH_CHAR* result, size_t capacity)
{
    PATH_CHAR base[MAX_PATH] = {};
    if ( export_->format >= FlightVideoFormat_MP4 && export_->temp_directory[0] ) {
#if defined(_WIN32)
        const PATH_CHAR separator = (PATH_CHAR)'\\';
#else
        const PATH_CHAR separator = (PATH_CHAR)'/';
#endif
        PATH_SNPRINTF(base, array_count(base), TO_PATH_STR("%s%cflight"),
                      export_->temp_directory, separator);
    } else {
        PATH_STRNCPY(base, export_->output_path, MAX_PATH);
        size_t length = PATH_STRLEN(base);
        i64 extension = -1;
        for ( i64 i = (i64)length - 1; i >= 0; --i ) {
            if ( base[i] == (PATH_CHAR)'\\' || base[i] == (PATH_CHAR)'/' ) { break; }
            if ( base[i] == (PATH_CHAR)'.' ) { extension = i; break; }
        }
        if ( extension >= 0 ) { base[extension] = 0; }
    }
    const b32 png = export_->format == FlightVideoFormat_PNG_SEQUENCE
                 || export_->format >= FlightVideoFormat_MP4;
    const PATH_CHAR* extension_text = png ? TO_PATH_STR("png") : TO_PATH_STR("jpg");
    return PATH_SNPRINTF(result, capacity, TO_PATH_STR("%s_%06d.%s"),
                         base, frame, extension_text) > 0;
}

static void
flight_video_write_file_func(void* context, void* data, int size)
{
    FILE** file = (FILE**)context;
    if ( *file && fwrite(data, (size_t)size, 1, *file) != 1 ) { *file = NULL; }
}

static b32
flight_video_path_to_utf8(const PATH_CHAR* path, char* output, size_t capacity)
{
#if defined(_WIN32)
    int count = WideCharToMultiByte(CP_UTF8, 0, path, -1, output, (int)capacity, NULL, NULL);
    return count > 0;
#else
    size_t length = strlen(path);
    if ( length >= capacity ) { return false; }
    memcpy(output, path, length + 1);
    return true;
#endif
}

static b32
flight_video_input_pattern(const FlightVideoExport* export_, char* result, size_t capacity)
{
    PATH_CHAR pattern[MAX_PATH] = {};
    PATH_CHAR base[MAX_PATH] = {};
    if ( export_->temp_directory[0] ) {
#if defined(_WIN32)
        const PATH_CHAR separator = (PATH_CHAR)'\\';
#else
        const PATH_CHAR separator = (PATH_CHAR)'/';
#endif
        PATH_SNPRINTF(base, array_count(base), TO_PATH_STR("%s%cflight"),
                      export_->temp_directory, separator);
    } else {
        PATH_STRNCPY(base, export_->output_path, MAX_PATH);
        size_t length = PATH_STRLEN(base);
        for ( i64 i = (i64)length - 1; i >= 0; --i ) {
            if ( base[i] == (PATH_CHAR)'\\' || base[i] == (PATH_CHAR)'/' ) { break; }
            if ( base[i] == (PATH_CHAR)'.' ) { base[i] = 0; break; }
        }
    }
    if ( PATH_SNPRINTF(pattern, array_count(pattern), TO_PATH_STR("%s_%%06d.png"), base) <= 0 ) {
        return false;
    }
    return flight_video_path_to_utf8(pattern, result, capacity);
}

static b32
flight_video_output_input_pattern(const FlightVideoExport* export_, char* result, size_t capacity)
{
    PATH_CHAR pattern[MAX_PATH] = {};
    PATH_CHAR base[MAX_PATH] = {};
    PATH_STRNCPY(base, export_->output_path, MAX_PATH);
    size_t length = PATH_STRLEN(base);
    for ( i64 i = (i64)length - 1; i >= 0; --i ) {
        if ( base[i] == (PATH_CHAR)'\\' || base[i] == (PATH_CHAR)'/' ) { break; }
        if ( base[i] == (PATH_CHAR)'.' ) { base[i] = 0; break; }
    }
    if ( PATH_SNPRINTF(pattern, array_count(pattern), TO_PATH_STR("%s_%%06d.png"), base) <= 0 ) {
        return false;
    }
    return flight_video_path_to_utf8(pattern, result, capacity);
}

static b32
flight_video_redirect_custom_command(FlightVideoExport* export_)
{
    char old_input[MAX_PATH * 2] = {};
    char new_input[MAX_PATH * 2] = {};
    if ( !flight_video_output_input_pattern(export_, old_input, sizeof(old_input))
         || !flight_video_input_pattern(export_, new_input, sizeof(new_input)) ) {
        return false;
    }
    char* found = strstr(export_->command, old_input);
    if ( !found ) { return true; }
    const size_t old_length = strlen(old_input);
    const size_t new_length = strlen(new_input);
    const size_t tail_length = strlen(found + old_length) + 1;
    if ( new_length + tail_length > sizeof(export_->command)
                                      - (size_t)(found - export_->command) ) {
        return false;
    }
    memmove(found + new_length, found + old_length, tail_length);
    memcpy(found, new_input, new_length);
    return true;
}

static bool
video_ffmpeg_command(FlightVideoExport* export_, const char* executable, int fps, bool loop, int repeats=0)
{
    if ( export_->format < FlightVideoFormat_MP4 ) { return false; }
    char input[MAX_PATH * 2] = {};
    char output[MAX_PATH * 2] = {};
    if ( !flight_video_input_pattern(export_, input, sizeof(input))
         || !flight_video_path_to_utf8(export_->output_path, output, sizeof(output)) ) {
        return false;
    }
    static const int mp4_crf[] = {18, 23, 28};
    static const int webm_crf[] = {24, 31, 38};
    const int quality = clamp(export_->quality_index, 0, 2);
    int result = 0;
    // Repeat the input sequence in FFmpeg so each cel is only rendered once.
    char repeat_option[48]={};
    if (repeats>0) snprintf(repeat_option,sizeof(repeat_option),"-stream_loop %d ",repeats);
    if (export_->format == FlightVideoFormat_GIF) {
        // Per-frame palettes avoid buffering the whole animation in the filter graph.
        result = snprintf(export_->command,sizeof(export_->command),
            "\"%s\" -y -framerate %d -i \"%s\" -filter_complex "
            "\"[0:v]split[a][b];[a]palettegen=stats_mode=single:reserve_transparent=0[p];"
            "[b][p]paletteuse=new=1:dither=bayer\" -loop %d \"%s\"",
            executable,fps,input,loop ? 0 : -1,output);
    } else if ( export_->format == FlightVideoFormat_MP4 ) {
        // H.264 with 4:2:0 chroma needs even dimensions. Keep all crop pixels.
        const char* padding = ((export_->width | export_->height) & 1)
            ? "-vf \"pad=ceil(iw/2)*2:ceil(ih/2)*2\" " : "";
        result = snprintf(export_->command, sizeof(export_->command),
            "\"%s\" -y %s-framerate %d -i \"%s\" %s-c:v libx264 -preset medium -crf %d "
            "-pix_fmt yuv420p -movflags +faststart \"%s\"",
            executable, repeat_option, fps, input, padding,
            mp4_crf[quality], output);
    } else {
        result = snprintf(export_->command, sizeof(export_->command),
            "\"%s\" -y %s-framerate %d -i \"%s\" -c:v libvpx-vp9 -b:v 0 -row-mt 1 -crf %d "
            "-pix_fmt yuv420p \"%s\"",
            executable, repeat_option, fps, input,
            webm_crf[quality], output);
    }
    return result > 0 && (size_t)result < sizeof(export_->command);
}

b32
milton_flight_video_build_ffmpeg_command(Milton* milton, PATH_CHAR* output_path)
{
    auto* job = milton->flight_video;
    if (output_path) PATH_STRNCPY(job->output_path,output_path,MAX_PATH);
    return video_ffmpeg_command(job,milton->settings->ffmpeg_path,flight_video_fps(job),false);
}

static void
flight_video_delete_sequence(FlightVideoExport* export_)
{
    if ( export_->format < FlightVideoFormat_MP4 ) { return; }
    for ( i32 i = 0; i <= export_->frame; ++i ) {
        PATH_CHAR filename[MAX_PATH] = {};
        if ( flight_video_sequence_path(export_, i, filename, array_count(filename)) ) {
#if defined(_WIN32)
            _wremove(filename);
#else
            remove(filename);
#endif
        }
    }
    if ( export_->temp_directory[0] ) {
        platform_remove_temp_directory(export_->temp_directory);
        export_->temp_directory[0] = 0;
    }
}

static bool
flight_video_write_sequence_frame(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    PATH_CHAR filename[MAX_PATH] = {};
    if ( !flight_video_sequence_path(export_, export_->frame, filename, array_count(filename)) ) {
        return false;
    }
    FILE* file = platform_fopen(filename, TO_PATH_STR("wb"));
    if ( !file ) { return false; }
    FILE* output = file;
    if ( export_->format == FlightVideoFormat_PNG_SEQUENCE
         || export_->format >= FlightVideoFormat_MP4 ) {
        stbi_write_png_to_func(flight_video_write_file_func, &output, export_->width, export_->height,
                               4, export_->pixels, 0);
    } else {
        if ( !tje_encode_with_func(flight_video_write_file_func, &output, 3,
                                   export_->width, export_->height, 4, export_->pixels) ) {
            output = NULL;
        }
    }
    if ( fclose(file) != 0 || !output ) { return false; }
    return true;
}

static bool
flight_video_write_avi_frame(Milton* milton)
{
    FlightVideoExport* export_ = milton->flight_video;
    FlightVideoMemoryBuffer jpeg = {};
    if ( !tje_encode_with_func(flight_video_memory_write, &jpeg, 3,
                               export_->width, export_->height, 4, export_->pixels) ) {
        if ( jpeg.data ) { mlt_free(jpeg.data, "Flight video JPEG"); }
        return false;
    }
    const long chunk_offset = ftell(export_->file);
    if ( jpeg.size < 0 || jpeg.size > UINT32_MAX || chunk_offset < 0
         || (u64)chunk_offset + (u64)jpeg.size + 8 > UINT32_MAX ) {
        mlt_free(jpeg.data, "Flight video JPEG");
        return false;
    }
    flight_video_start_chunk(export_->file, "00dc", (u32)jpeg.size);
    fwrite(jpeg.data, (size_t)jpeg.size, 1, export_->file);
    if ( jpeg.size & 1 ) { fputc(0, export_->file); }
    push(&export_->indices, FlightVideoIndex{
        (u32)(chunk_offset - export_->movi_data_offset), (u32)jpeg.size});
    mlt_free(jpeg.data, "Flight video JPEG");
    return ferror(export_->file) == 0;
}

static b32
flight_video_close_avi(Milton* milton, b32 successful)
{
    FlightVideoExport* export_ = milton->flight_video;
    FILE* file = export_->file;
    if ( !file ) { return successful; }
    if ( successful && !flight_video_finish_list(file, export_->movi_size_offset) ) { successful = false; }
    if ( successful ) {
        flight_video_write_fourcc(file, "idx1");
        flight_video_write_u32(file, (u32)export_->indices.count * sizeof(AviIndexEntry));
        for ( i64 i = 0; i < export_->indices.count; ++i ) {
            AviIndexEntry entry = {};
            memcpy(entry.id, "00dc", 4);
            entry.flags = 0x10;
            entry.offset = export_->indices[i].offset;
            entry.size = export_->indices[i].size;
            fwrite(&entry, sizeof(entry), 1, file);
        }
        const long end = ftell(file);
        if ( end >= 8 && fseek(file, 4, SEEK_SET) == 0 ) {
            flight_video_write_u32(file, (u32)(end - 8));
            fseek(file, end, SEEK_SET);
        }
    }
    if ( fclose(file) != 0 ) { successful = false; }
    export_->file = NULL;
    return successful;
}

static i32
flight_video_fps(const FlightVideoExport* export_)
{
    static const i32 rates[] = {24, 30, 60};
    const i32 index = (i32)clamp((f32)export_->fps_index, 0.0f, 2.0f);
    return rates[index];
}

static v2i
flight_video_resolution(const FlightVideoExport* export_)
{
    static const v2i resolutions[] = {
        {640, 360}, {854, 480}, {1280, 720},
        {1920, 1080}, {2560, 1440}, {3840, 2160},
    };
    const i32 index = (i32)clamp((f32)export_->resolution, 0.0f,
                                 (f32)(FlightVideoResolution_COUNT - 1));
    return resolutions[index];
}

void
milton_flight_video_start(Milton* milton, PATH_CHAR* output_path)
{
    FlightVideoExport* export_ = milton->flight_video;
    milton_flight_video_cancel(milton);
    const i64 keyframe_count = milton->canvas->flight_path.count;
    if ( keyframe_count < 2 || !output_path ) {
        platform_dialog(loc(TXT_dialog_add_at_least_two_flight_path_keyframes_before), loc(TXT_ui_render_to_video));
        return;
    }
    if ( export_->format >= FlightVideoFormat_MP4 ) {
        export_->ffmpeg_verified = platform_ffmpeg_verify(
            milton->settings->ffmpeg_path, export_->ffmpeg_version,
            sizeof(export_->ffmpeg_version));
        if ( !export_->ffmpeg_verified ) {
            platform_dialog(loc(TXT_dialog_verify_the_ffmpeg_executable_in_settings_before_exporting),
                            loc(TXT_ui_render_to_video));
            return;
        }
    }
    export_->endpoint = milton->canvas->flight_path.data[keyframe_count - 1].time;
    const i32 fps = flight_video_fps(export_);
    export_->total_frames = max(1, (i32)ceil(export_->endpoint * fps));
    export_->frame = 0;
    v2i size = flight_video_resolution(export_);
    export_->width = size.w;
    export_->height = size.h;
    export_->saved_view = *milton->view;
    export_->saved_frame = canvas_frame(milton->canvas);
    PATH_STRNCPY(export_->output_path, output_path, MAX_PATH);
    if ( export_->format >= FlightVideoFormat_MP4 ) {
        if ( !platform_create_temp_directory(TO_PATH_STR("milton-flight"),
                                             export_->temp_directory,
                                             array_count(export_->temp_directory)) ) {
            platform_dialog(loc(TXT_dialog_could_not_create_a_temporary_directory_for_video),
                            loc(TXT_ui_render_to_video));
            return;
        }
    }
    if ( export_->format >= FlightVideoFormat_MP4
         && !export_->command[0] && export_->custom_command ) {
        flight_video_delete_sequence(export_);
        platform_dialog(loc(TXT_dialog_enter_an_ffmpeg_command_before_rendering), loc(TXT_ui_render_to_video));
        return;
    }
    if ( export_->format >= FlightVideoFormat_MP4 && !export_->custom_command
         && !milton_flight_video_build_ffmpeg_command(milton, output_path) ) {
        flight_video_delete_sequence(export_);
        platform_dialog(loc(TXT_dialog_could_not_build_the_ffmpeg_command), loc(TXT_ui_render_to_video));
        return;
    }
    if ( export_->format >= FlightVideoFormat_MP4 && export_->custom_command
         && !flight_video_redirect_custom_command(export_) ) {
        flight_video_delete_sequence(export_);
        platform_dialog(loc(TXT_dialog_could_not_redirect_the_custom_ffmpeg_command_to),
                        loc(TXT_ui_render_to_video));
        return;
    }
    size_t pixel_count = (size_t)size.w * (size_t)size.h * 4;
    export_->pixels = (u8*)mlt_calloc(pixel_count, 1, "Flight video pixels");
    if ( !export_->pixels ) {
        if ( export_->format >= FlightVideoFormat_MP4 ) { flight_video_delete_sequence(export_); }
        platform_dialog(loc(TXT_dialog_could_not_allocate_the_selected_render_resolution), loc(TXT_ui_render_to_video));
        return;
    }
    if ( export_->format == FlightVideoFormat_MJPEG_AVI ) {
        export_->file = platform_fopen(output_path, TO_PATH_STR("wb"));
        if ( !export_->file || !flight_video_write_avi_header(milton) ) {
            if ( export_->file ) { fclose(export_->file); export_->file = NULL; }
            if ( export_->pixels ) {
                mlt_free(export_->pixels, "Flight video pixels");
                export_->pixels = NULL;
            }
            platform_dialog(loc(TXT_dialog_could_not_create_the_avi_file), loc(TXT_ui_render_to_video));
            return;
        }
    }
    milton_flight_path_stop(milton);
    gpu_begin_video_frames(milton->renderer);
    export_->active = true;
    milton->platform->force_next_frame = true;
}

static void
flight_video_restore_camera(Milton* m)
{
    auto* job=m->flight_video;
    if (!canvas_enter_frame(m,job->saved_frame)) return;
    *m->view=job->saved_view;
    m->canvas->continuous_units=0;
    milton_update_brushes(m);
    gpu_update_canvas(m->renderer,m->canvas,m->view);
}

void
milton_flight_video_cancel(Milton* milton)
{
    FlightVideoExport* export_ = milton ? milton->flight_video : NULL;
    if ( !export_ ) { return; }
    gpu_end_video_frames(milton->renderer);
    const bool was_active = export_->active || export_->file;
    if ( export_->process ) {
        platform_process_stop(export_->process);
        export_->process = NULL;
    }
    export_->ffmpeg_running = false;
    if ( export_->file ) { flight_video_close_avi(milton, false); }
    if ( export_->pixels ) {
        mlt_free(export_->pixels, "Flight video pixels");
        export_->pixels = NULL;
    }
    release(&export_->indices);
    if ( export_->format >= FlightVideoFormat_MP4 ) { flight_video_delete_sequence(export_); }
    if ( was_active && milton->view && milton->renderer ) {
        flight_video_restore_camera(milton);
    }
    export_->active = false;
}

void
milton_flight_video_tick(Milton* milton)
{
    if ( !milton || !milton->flight_video ) { return; }
    FlightVideoExport* export_ = milton->flight_video;
    if ( !export_->active ) { return; }
    if ( export_->ffmpeg_running ) {
        b32 finished = false;
        int exit_code = 1;
        if ( !platform_process_poll(export_->process, &finished, &exit_code) ) {
            platform_process_stop(export_->process);
            export_->process = NULL;
            export_->ffmpeg_running = false;
            export_->active = false;
            flight_video_delete_sequence(export_);
            platform_dialog(loc(TXT_dialog_could_not_monitor_the_ffmpeg_process), loc(TXT_ui_render_to_video));
            return;
        }
        if ( finished ) {
            export_->process = NULL;
            export_->ffmpeg_running = false;
            export_->active = false;
            flight_video_delete_sequence(export_);
            platform_dialog(exit_code == 0 ? loc(TXT_dialog_flight_path_video_export_completed)
                                           : loc(TXT_dialog_ffmpeg_failed_to_encode_the_rendered_frames_check),
                            loc(TXT_ui_render_to_video));
            return;
        }
        if ( milton->platform ) { milton->platform->force_next_frame = true; }
        return;
    }
    const double frame_time = export_->total_frames > 1
        ? min(export_->endpoint, (double)export_->frame / flight_video_fps(export_))
        : export_->endpoint;
    milton_flight_path_seek(milton, frame_time);
    CanvasView export_view = *milton->view;
    CanvasView saved_view = export_view;
    if ( saved_view.screen_size.h > 0 ) {
        export_view.scale = clamp(
            (i64)llround((double)export_view.scale * (double)saved_view.screen_size.h / export_->height),
            milton_min_scale(milton), milton_max_scale(milton));
    }
    *milton->view = export_view;
    const i32 x = (saved_view.screen_size.w - export_->width) / 2;
    const i32 y = (saved_view.screen_size.h - export_->height) / 2;
    b32 ok = gpu_render_to_buffer(milton, export_->pixels, 1, x, y,
                                  export_->width, export_->height, 1.0f);
    *milton->view = saved_view;
    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
    if ( ok ) {
        ok = export_->format == FlightVideoFormat_MJPEG_AVI
           ? flight_video_write_avi_frame(milton)
           : flight_video_write_sequence_frame(milton);
    }
    if ( !ok ) {
        milton_flight_video_cancel(milton);
        platform_dialog(loc(TXT_dialog_video_rendering_failed_some_output_files_may_have), loc(TXT_ui_render_to_video));
        return;
    }

    ++export_->frame;
    if ( export_->frame >= export_->total_frames ) {
        gpu_end_video_frames(milton->renderer);
        if ( export_->format >= FlightVideoFormat_MP4 ) {
            if ( export_->pixels ) {
                mlt_free(export_->pixels, "Flight video pixels");
                export_->pixels = NULL;
            }
            release(&export_->indices);
            flight_video_restore_camera(milton);
            export_->process = platform_process_start(export_->command);
            if ( !export_->process ) {
                export_->active = false;
                flight_video_delete_sequence(export_);
                platform_dialog(loc(TXT_dialog_could_not_start_ffmpeg), loc(TXT_ui_render_to_video));
                return;
            }
            export_->ffmpeg_running = true;
            if ( milton->platform ) { milton->platform->force_next_frame = true; }
            return;
        }
        b32 completed = export_->format != FlightVideoFormat_MJPEG_AVI
                     || flight_video_close_avi(milton, true);
        mlt_free(export_->pixels, "Flight video pixels");
        export_->pixels = NULL;
        release(&export_->indices);
        flight_video_restore_camera(milton);
        export_->active = false;
        platform_dialog(completed ? loc(TXT_dialog_flight_path_video_export_completed)
                                  : loc(TXT_dialog_video_frames_rendered_but_finalizing_the_avi_file),
                        loc(TXT_ui_render_to_video));
    } else if ( milton->platform ) {
        milton->platform->force_next_frame = true;
    }
}
