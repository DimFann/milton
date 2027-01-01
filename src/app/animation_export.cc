// SPDX-License-Identifier: GPL-3.0-or-later

// Keep the sequence and encoded output private until FFmpeg succeeds.
struct AnimationExportJob {
    FlightVideoExport video{};
    ~AnimationExportJob() {
        if (video.process) platform_process_stop(video.process);
        if (video.output_path[0]) persist_remove_file(video.output_path);
        if (video.temp_directory[0]) flight_video_delete_sequence(&video);
    }
};

template<class Show>
static Texts render_animation_sequence(Milton* m, const PendingExport& request,
                                       FlightVideoExport& job, Show show)
{
    ImageTiles tiles;
    auto size=request.size;
    bool stream=u64(size.w)*size.h>(1ull<<24);
    int edge=stream ? min(2048,16777216/size.w) : 2048;
    if (!tiles.init(m,request.bounds,size,edge,request.selection))
        return TXT_dialog_cannot_export_this_selection_invalid_dimensions_or_canvas;

    // Restore the editor's cels before ImageTiles restores the display, even on cancellation.
    struct Restore {
        CanvasState* canvas;
        ~Restore() { animation_sync_artwork(canvas); }
    } restore{m->canvas};
    int band=stream ? min(tiles.edge,size.h) : size.h;
    std::unique_ptr<u8,decltype(&free)> pixels((u8*)malloc(size_t(size.w)*band*4),&free);
    if (!pixels) return TXT_MSG_memerr_did_not_write;

    PATH_CHAR previous[MAX_PATH]={};
    for (job.frame=0;job.frame<job.total_frames;++job.frame) {
        if (!show(TXT_ui_rendering_frame_d_of_d,job.frame+1,job.frame,job.total_frames))
            return TXT_Count;
        PATH_CHAR filename[MAX_PATH]={};
        if (!flight_video_sequence_path(&job,job.frame,filename,array_count(filename)))
            return TXT_dialog_unknown_error_when_writing_to_file;
        int frame=m->canvas->animation->playback_start+job.frame;
        if (!animation_sync_artwork(m->canvas,frame) && job.frame>0) {
            if (!persist_copy_file(previous,filename)) return TXT_dialog_unknown_error_when_writing_to_file;
            continue;
        }
        ImageWriter output;
        Texts error=output.open(filename,size);
        if (error!=TXT_Count) return error;
        auto render=[&](int i,u8* dst) { return tiles.render(m,i,dst,size.w,1.f); };
        auto write=[&](u8* dst,int lines) { return !output.stream || output.rows(dst,lines); };
        auto finalize=[&]() { return (output.stream || output.rows(pixels.get(),size.h)) && output.finish(); };
        if (!export_image_bands(tiles,output.stream,pixels.get(),render,write,finalize,
                                [](Texts,int,int) { return true; }))
            return TXT_dialog_unknown_error_when_writing_to_file;
        PATH_STRNCPY(previous,filename,MAX_PATH);
    }
    return TXT_export_animation_done;
}

template<class Show>
static Texts export_animation(Milton* m, const PendingExport& request, Show show)
{
    FlightVideoFormat format;
    const PATH_CHAR* extension;
    switch (request.kind) {
        case FileKind_VIDEO_MP4: format=FlightVideoFormat_MP4; extension=TO_PATH_STR("mp4"); break;
        case FileKind_VIDEO_WEBM: format=FlightVideoFormat_WEBM; extension=TO_PATH_STR("webm"); break;
        case FileKind_GIF: format=FlightVideoFormat_GIF; extension=TO_PATH_STR("gif"); break;
        default: return TXT_dialog_cannot_export_this_selection_invalid_dimensions_or_canvas;
    }
    auto limits=export_limits(request.kind);
    if (!animation_export_available(m->canvas)
        || request.size.w<1 || request.size.h<1 || request.size.w>limits.w || request.size.h>limits.h)
        return TXT_dialog_cannot_export_this_selection_invalid_dimensions_or_canvas;

    auto& t=*m->canvas->animation;
    AnimationExportJob storage;
    auto& job=storage.video;
    job.format=format;
    job.width=request.size.w;
    job.height=request.size.h;
    job.total_frames=t.playback_end-t.playback_start;
    if (!platform_create_temp_directory(TO_PATH_STR("milton-animation"),job.temp_directory,
                                        array_count(job.temp_directory)) ||
        PATH_STRLEN(job.temp_directory)+40>=MAX_PATH)
        return TXT_dialog_could_not_create_a_temporary_directory_for_video;
    PATH_SNPRINTF(job.output_path,MAX_PATH,TO_PATH_STR("%s/animation.%s"),job.temp_directory,extension);
    if (!video_ffmpeg_command(&job,m->settings->ffmpeg_path,t.fps,t.loop,request.loop_count))
        return TXT_dialog_could_not_build_the_ffmpeg_command;
    Texts result=render_animation_sequence(m,request,job,show);
    if (result!=TXT_export_animation_done) return result;

#if defined(_WIN32)
    job.process=platform_process_start(job.command);
#else
    job.process=platform_process_start((std::string("exec ")+job.command).c_str());
#endif
    if (!job.process) return TXT_dialog_could_not_start_ffmpeg;
    while (true) {
        if (!show(TXT_ui_encoding_with_ffmpeg,0,job.total_frames,job.total_frames)) return TXT_Count;
        b32 finished=false;
        int status=1;
        if (!platform_process_poll(job.process,&finished,&status))
            return TXT_dialog_could_not_monitor_the_ffmpeg_process;
        if (finished) {
            job.process=nullptr;
            if (status!=0) return TXT_dialog_ffmpeg_failed_to_encode_the_rendered_frames_check;
            break;
        }
        SDL_Delay(40);
    }
    if (!platform_move_file(job.output_path,request.path)
        && (PATH_STRLEN(request.path)+20>=MAX_PATH || !persist_copy_file(job.output_path,request.path)))
        return TXT_dialog_unknown_error_when_writing_to_file;
    return TXT_export_animation_done;
}

static void run_animation_export(Milton* m, EditorPresentation& display, const PendingExport& request)
{
    auto show=[&](Texts stage,int index,int done,int total) {
        return show_export_progress(m,display,stage,index,done,total,true);
    };
    Texts result=export_animation(m,request,show);
    if (result!=TXT_Count)
        platform_dialog(loc(result),loc(result==TXT_export_animation_done ?
                        TXT_dialog_success_message : TXT_dialog_export_error));
}
