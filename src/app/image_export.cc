// Export is modal so the selected geometry and camera remain stable. Only
// the window thread touches GPU presentation. Encoders can run independently.
static void
run_image_export(Milton* m,EditorPresentation& display,const PendingImageExport& request)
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
    if (!tiles.init(m,request.bounds,size,edge)) {
        platform_dialog(loc(TXT_dialog_cannot_export_this_selection_invalid_dimensions_or_canvas),
                        loc(TXT_dialog_export_error));
        return;
    }
    int total=tiles.rows*tiles.cols;
    bool quit=false;
    auto show = [&](Texts stage,int index,int done) {
        SDL_PumpEvents();
        quit=SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
        if (quit) return;
        display.new_frame();
        ImGui::NewFrame();
        ImVec2 screen=ImGui::GetIO().DisplaySize;
        ImGui::GetBackgroundDrawList()->AddRectFilled({0,0},screen,IM_COL32(28,28,28,255));
        ImGui::SetNextWindowPos({screen.x/2,screen.y/2},ImGuiCond_Always,{0.5f,0.5f});
        ImGui::Begin("##image_progress",nullptr,ImGuiWindowFlags_NoDecoration |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        if (stage==TXT_export_finalizing || stage==TXT_dialog_image_exported_successfully)
            ImGui::TextUnformatted(loc(stage));
        else ImGui::Text(loc(stage),index,total);
        ImGui::ProgressBar(float(done)/(total+1),{320*m->gui->scale,0},"");
        ImGui::End();
        display.compose(m->renderer,screen.x>0 && screen.y>0);
        display.present(m->settings->vsync_off ? 0 : 1);
    };
    int band=output.stream ? min(tiles.edge,size.h) : size.h;
    auto pixels=(u8*)mlt_calloc(size_t(size.w)*band,4,"Export pixels");
    if (!pixels) {
        platform_dialog(loc(TXT_MSG_memerr_did_not_write),loc(TXT_error));
        return;
    }
    bool ok=true;
    for (int row=0;row<tiles.rows && ok && !quit;++row) {
        int first=row*tiles.edge;
        int lines=min(tiles.edge,size.h-first);
        u8* dst=pixels+(output.stream ? 0 : size_t(first)*size.w*4);
        for (int col=0;col<tiles.cols;++col) {
            int i=row*tiles.cols+col;
            show(TXT_export_render_tile,i+1,i);
            if (quit) break;
            ok=tiles.render(m,i,dst+col*tiles.edge*4,size.w,request.alpha);
            if (!ok) break;
        }
        if (!ok || quit) break;
        int done=(row+1)*tiles.cols;
        show(TXT_export_write_tile,done,done);
        if (request.selection) {
            v4f bg=request.alpha ? color_rgb_to_rgba(m->renderer->background_color,request.alpha) : v4f{};
            selection_clip_export(m->view,request.selection,request.bounds,size,dst,bg,first,lines);
        }
        if (output.stream) ok=output.rows(dst,lines);
    }
    if (ok && !quit) {
        show(TXT_export_finalizing,total,total);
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
        ok=job.success;
    }
    mlt_free(pixels,"Export pixels");
    if (quit) return;
    if (ok) show(TXT_dialog_image_exported_successfully,total,total+1);
    platform_dialog(loc(ok ? TXT_dialog_image_exported_successfully : TXT_dialog_unknown_error_when_writing_to_file),
                    loc(ok ? TXT_dialog_success_message : TXT_dialog_export_error));
}
