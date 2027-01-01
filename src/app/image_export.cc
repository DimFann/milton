// Count logical output tiles. GPU retries happen inside render and the
// last progress step belongs to the encoder and destination replacement.
template<class Render,class Write,class Finalize,class Show>
static bool export_image_bands(const ImageTiles& tiles,bool stream,u8* pixels,
                               Render render,Write write,Finalize finalize,Show show)
{
    int total=tiles.rows*tiles.cols;
    auto size=tiles.resolution;
    for (int row=0;row<tiles.rows;++row) {
        int first=row*tiles.edge;
        int lines=min(tiles.edge,size.h-first);
        u8* dst=pixels+(stream ? 0 : size_t(first)*size.w*4);
        for (int col=0;col<tiles.cols;++col) {
            int i=row*tiles.cols+col;
            if (!show(TXT_export_render_tile,i+1,i) || !render(i,dst+col*tiles.edge*4)) return false;
        }
        int done=(row+1)*tiles.cols;
        if (!show(TXT_export_write_tile,done,done) || !write(dst,lines)) return false;
    }
    if (!show(TXT_export_finalizing,total,total) || !finalize()) return false;
    return show(TXT_dialog_image_exported_successfully,total,total+1);
}

static bool compose_export_progress(Milton* m, EditorPresentation& display, Texts stage,
                                 int index, int done, int total, bool animation)
{
    display.new_frame();
    ImGui::NewFrame();
    ImVec2 screen=ImGui::GetIO().DisplaySize;
    ImGui::GetBackgroundDrawList()->AddRectFilled({0,0},screen,IM_COL32(28,28,28,255));
    ImGui::SetNextWindowPos({screen.x/2,screen.y/2},ImGuiCond_Always,{0.5f,0.5f});
    ImGui::Begin("##image_progress",nullptr,ImGuiWindowFlags_NoDecoration |
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    if (stage==TXT_ui_encoding_with_ffmpeg || stage==TXT_export_finalizing || stage==TXT_dialog_image_exported_successfully)
        ImGui::TextUnformatted(loc(stage));
    else ImGui::Text(loc(stage),index,total);
    ImGui::ProgressBar(float(done)/(total+1),{320*m->gui->scale,0},"");
    if (animation) ImGui::TextDisabled("%s",loc(TXT_export_cancel_escape));
    ImGui::End();
    bool visible=screen.x>0 && screen.y>0;
    display.compose(nullptr,visible);
    return visible;
}

static bool show_export_progress(Milton* m, EditorPresentation& display, Texts stage,
                                 int index, int done, int total, bool animation)
{
    SDL_PumpEvents();
    bool quit=SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
    if (quit || (animation && SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_ESCAPE])) return false;
    if (!compose_export_progress(m,display,stage,index,done,total,animation)) return true;
    display.present(m->settings->vsync_off ? 0 : 1);
    return true;
}

// Export is modal so the selected geometry and camera remain stable. Only
// the window thread touches GPU presentation. Encoders can run independently.
static void
run_image_export(Milton* m,EditorPresentation& display,const PendingExport& request)
{
    ImageTiles tiles;
    ImageWriter output;
    auto size=request.size;
    Texts error=output.open(request.path,size);
    if (error!=TXT_Count) {
        platform_dialog(loc(error),loc(TXT_dialog_export_error));
        return;
    }
    int edge=output.stream ? min(2048,16777216/size.w) : 2048;
    if (!tiles.init(m,request.bounds,size,edge,request.selection)) {
        platform_dialog(loc(TXT_dialog_cannot_export_this_selection_invalid_dimensions_or_canvas),
                        loc(TXT_dialog_export_error));
        return;
    }
    int total=tiles.rows*tiles.cols;
    bool quit=false;
    auto show = [&](Texts stage,int index,int done) {
        quit=!show_export_progress(m,display,stage,index,done,total,false);
        return !quit;
    };
    int band=output.stream ? min(tiles.edge,size.h) : size.h;
    auto pixels=(u8*)mlt_calloc(size_t(size.w)*band,4,"Export pixels");
    if (!pixels) {
        platform_dialog(loc(TXT_MSG_memerr_did_not_write),loc(TXT_error));
        return;
    }
    auto render=[&](int i,u8* dst) {
        return tiles.render(m,i,dst,size.w,request.alpha);
    };
    auto write=[&](u8* dst,int lines) {
        return !output.stream || output.rows(dst,lines);
    };
    auto finalize=[&]() {
        tiles.finish();
        struct Encode {
            ImageWriter* writer;
            u8* data;
            std::atomic_bool done{false};
            bool success=false;
        } job{&output,pixels};
        auto encode=[](void* arg) -> int {
            auto& job=*static_cast<Encode*>(arg);
            auto& file=*job.writer;
            job.success=(file.stream || file.rows(job.data,file.size.h)) && file.finish();
            job.done.store(true);
            return 0;
        };
        if (auto* worker=SDL_CreateThread(encode,"Image encoder",&job)) {
            while (!job.done.load()) {
                SDL_PumpEvents();
                SDL_Delay(10);
            }
            SDL_WaitThread(worker,nullptr);
        } else encode(&job);
        return job.success;
    };
    bool ok=export_image_bands(tiles,output.stream,pixels,render,write,finalize,show);
    tiles.finish();
    mlt_free(pixels,"Export pixels");
    if (quit) return;
    platform_dialog(loc(ok ? TXT_dialog_image_exported_successfully : TXT_dialog_unknown_error_when_writing_to_file),
                    loc(ok ? TXT_dialog_success_message : TXT_dialog_export_error));
}
