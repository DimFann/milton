#include "canvas/raster.h"
#include "tools/edit.h"
#include "persistence/mlta.h"

static bool test_editor_scene()
{
    auto layer = std::make_unique<Layer>();
    layer->alpha = 1;
    layer->flags = LayerFlags_VISIBLE;
    layer->strokes.count = 1;
    auto& stroke = layer->strokes.root.data[0];
    stroke.brush = default_brush();
    stroke.brush.color = {0.25f,0.5f,0,0.5f};
    stroke.brush.shape = BrushShape_BRISTLE;
    stroke.bristles = &DEFAULT_BRISTLES;
    stroke.num_points = 1;
    v2l points[] = {{123,456}};
    float pressure[] = {0.8f};
    stroke.points = points;
    stroke.pressures = pressure;
    CanvasState canvas{};
    canvas.root_layer = canvas.working_layer = layer.get();
    CanvasView view{};
    view.scale = 123;
    view.pan_center = {123,456};
    view.zoom_center = {10,20};
    EditorScene meta{};
    auto& doc = meta.document;
    if (!editor_scene(&canvas,view,meta)) return false;
    if (doc.size() != 1 || doc.stroke(0).brush.rgba != 0x80ff0080 || !doc.stroke(0).brush.bristles
        || !speckle_map_equal(DEFAULT_BRISTLES,*doc.stroke(0).brush.bristles)
        || meta.view.units_per_pixel != 123 || meta.view.center.y != 456 || meta.view.anchor.x != 10)
        return false;
    stroke.group_id = 1;
    return !editor_scene(&canvas,view,meta) && doc.size() == 1;
}

static bool test_scene()
{
#define SCENE_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Scene check failed at %d\n", __LINE__); return false; } } while (0)
    SCENE_CHECK(test_editor_scene());
    {
        mlt::Viewport camera{};
        camera.units_per_pixel=1;
        mlt::Stroke line;
        line.brush.radius=1;
        line.samples={{{0,1}},{{20000,1}}};
        int dabs=0;
        SCENE_CHECK(mlt::sample_stroke(line,camera,20001,3,[&](const mlt::Dab& d) {
            return d.x==0.5f*dabs++;
        }));
        SCENE_CHECK(dabs==40001);
    }
    {
        // Preserve the fractional center across mirrored views and tile
        // origins even when the absolute coordinates exceed double precision.
        mlt::Viewport camera{};
        camera.center = {1ll<<56,-(1ll<<56)};
        camera.units_per_pixel = 16;
        camera.mirrored = true;
        camera.anchor = {32,32};
        mlt::Stroke stroke;
        stroke.brush.radius = 32;
        stroke.samples.push_back({{camera.center.x+4,camera.center.y-12}});
        SCENE_CHECK(stroke.prepare());
        int calls = 0;
        for (int shift : {0,16}) {
            camera.anchor.x = 32-shift;
            SCENE_CHECK(mlt::sample_stroke(stroke,camera,64,64,[&](const mlt::Dab& d) {
                ++calls;
                return d.x==31.75f-shift && d.y==31.25f;
            }));
        }
        SCENE_CHECK(calls==2);
        std::atomic_bool stop{true};
        std::vector<mlt::Pixel> layer(64*64);
        std::vector<float> coverage;
        SCENE_CHECK(!mlt::composite::paint(stroke,camera,64,64,layer,coverage,&stop));
        SCENE_CHECK(!mlt::composite::blur(layer,64,64,5,true,nullptr,1,false,nullptr,&stop));
    }
    {
        std::vector<mlt::Pixel> pixels(9);
        pixels[4] = mlt::Pixel::from_rgba(0xff00ffff);
        mlt::composite::blur(pixels,3,3,1,false,nullptr,1,true);
        SCENE_CHECK(pixels[4].alpha > .10f && pixels[4].alpha < .12f
                    && pixels[4].rgb[0]==1 && pixels[4].rgb[2]==1 && !pixels[3].alpha);
    }
    mlt::Document doc;
    mlt::Viewport view;
    view.units_per_pixel = 1;
    mlt::Brush ink;
    ink.rgba = 0xff0000ff;
    ink.radius = 4;
    mlt::Mask mask{{{3,3},{37,3},{37,30},{3,30}}};
    SCENE_CHECK(mlt::fill(doc,ink,mask));
    auto saved = doc.snapshot();
    SCENE_CHECK(doc.set_layer({11,"blue",0.5f}));
    ink.rgba = 0x0000ffff;
    SCENE_CHECK(doc.begin(ink,{{0,12}}) && doc.append({{49,12}}));
    auto preview = doc.snapshot();
    SCENE_CHECK(doc.current(preview) && doc.commit() && !doc.current(preview));
    SCENE_CHECK(saved.scene->strokes.size() == 1 && !doc.current(saved));
    mlt::Frame frame;
    SCENE_CHECK(mlt::render(doc.snapshot(),view,50,35,frame,nullptr,16));
    auto channel = [&](int x,int y,int c) { return frame.pixels[4*(y*50+x)+c]; };
    SCENE_CHECK(channel(20,12,0)==128 && channel(20,12,2)==128 && channel(20,12,3)==255);
    SCENE_CHECK(channel(2,5,3)==0 && channel(20,5,3)==255);
    std::vector<std::uint8_t> selected;
    SCENE_CHECK(mlt::membrane::select(frame,{10,6},selected) && selected[6*50+10] && !selected[0]);
    SCENE_CHECK(!mlt::membrane::select(frame,{0,0},selected));
    SCENE_CHECK(doc.remove_layer(0) && doc.size()==1 && doc.undo() && doc.size()==2 && doc.redo());
    SCENE_CHECK(doc.undo() && doc.active_layer()==11);
    for (auto mode : {mlt::PaintMode::erase,mlt::PaintMode::cut}) {
        ink.mode = mode;
        SCENE_CHECK(doc.begin(ink,{{20,12}}) && doc.commit());
        SCENE_CHECK(mlt::render(doc.snapshot(),view,50,35,frame) && channel(20,12,0)==255);
        SCENE_CHECK(doc.undo());
    }
    for (auto mode : {mlt::PaintMode::blur,mlt::PaintMode::spectral_blur}) {
        ink.mode = mode;
        SCENE_CHECK(doc.begin(ink,{{20,16}}) && doc.commit());
        SCENE_CHECK(mlt::render(doc.snapshot(),view,50,35,frame,nullptr,16));
        SCENE_CHECK(channel(20,16,2)>0 && channel(20,16,2)<128);
        mlt::Frame full;
        SCENE_CHECK(mlt::render(doc.snapshot(),view,50,35,full));
        for (std::size_t i=0; i<frame.pixels.size(); ++i)
            SCENE_CHECK(std::abs(int(frame.pixels[i])-full.pixels[i])<=1);
    }
    mlt::Frame previous,reference;
    SCENE_CHECK(mlt::render(doc.snapshot(),view,512,128,previous));
    ink.mode = mlt::PaintMode::paint;
    SCENE_CHECK(doc.begin(ink,{{450,80}}) && doc.commit());
    SCENE_CHECK(mlt::render(doc.snapshot(),view,512,128,previous) && previous.rendered_tiles==1);
    SCENE_CHECK(mlt::render(doc.snapshot(),view,512,128,reference) && previous.pixels==reference.pixels);
    // Insert and remove a stroke under the existing blur stack. The
    // unchanged stroke at x=450 must not force a second tile update.
    auto edited = std::make_shared<mlt::Scene>(*previous.source.scene);
    auto under = std::make_shared<mlt::Stroke>();
    under->brush = ink;
    under->layer = 11;
    under->samples.push_back({{25,16}});
    SCENE_CHECK(under->prepare());
    edited->strokes.insert(edited->strokes.begin(),under);
    mlt::Snapshot insertion{edited,0,edited};
    mlt::Frame cold;
    SCENE_CHECK(mlt::render(insertion,view,512,128,previous) && previous.rendered_tiles==1);
    SCENE_CHECK(mlt::render(insertion,view,512,128,cold) && previous.pixels==cold.pixels);
    SCENE_CHECK(mlt::render(doc.snapshot(),view,512,128,previous) && previous.rendered_tiles==1
                && previous.pixels==reference.pixels);
    // Two nearby deformations enclose the distant x=450 stroke in paint order.
    auto grouped=std::make_shared<mlt::Scene>(*edited);
    grouped->strokes.push_back(under);
    SCENE_CHECK(mlt::render({grouped,0,grouped},view,512,128,previous));
    auto moved=std::make_shared<mlt::Scene>(*grouped);
    auto shifted=std::make_shared<mlt::Stroke>(*under);
    shifted->samples[0].point.x+=4;
    SCENE_CHECK(shifted->prepare());
    moved->strokes.front()=moved->strokes.back()=shifted;
    mlt::Snapshot deformation{moved,0,moved};
    mlt::Frame exact;
    SCENE_CHECK(mlt::render(deformation,view,512,128,previous) && previous.rendered_tiles==1);
    SCENE_CHECK(mlt::render(deformation,view,512,128,exact) && previous.pixels==exact.pixels);
    SCENE_CHECK(doc.undo() && mlt::render(doc.snapshot(),view,50,35,frame));
    std::atomic_bool cancel{true};
    SCENE_CHECK(!mlt::render(saved,view,50,35,frame,&cancel) && doc.current(frame.source));
    mlt::mlta::Bytes bytes,copy;
    mlt::Document loaded;
    SCENE_CHECK(mlt::mlta::encode(doc,bytes) && mlt::mlta::decode(bytes,loaded));
    SCENE_CHECK(loaded.layers().size()==2 && loaded.active_layer()==11 && !loaded.undo());
    SCENE_CHECK(mlt::mlta::encode(loaded,copy) && bytes==copy);
    bytes.pop_back();
    SCENE_CHECK(!mlt::mlta::decode(bytes,loaded) && loaded.size()==doc.size());
    SCENE_CHECK(mlt::liquefy(doc,{20,16},6,{1,0}) && doc.stroke(3).samples[0].point.x==21);
    SCENE_CHECK(doc.undo() && doc.stroke(3).samples[0].point.x==20);
    SCENE_CHECK(mlt::transform(doc,{{10,10},{30,30}},{0,0},{5,0},1,0) && doc.stroke(3).samples[0].point.x==25);
    mlt::Point p;
    SCENE_CHECK(mlt::project({0,0},{6,2},{10,10},p) && p.x==4 && p.y==4);
#undef SCENE_CHECK
    return true;
}
