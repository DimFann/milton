// Large PNGs use bounded row storage. A single zlib stream consists of
// stored deflate blocks in consecutive IDAT chunks. Ordinary exports keep
// the compressed PNG and JPEG encoders.
struct ImageWriter {
    FILE* file=nullptr;
    PATH_CHAR* destination=nullptr;
    std::basic_string<PATH_CHAR> temporary;
    v2i size{};
    int written=0;
    bool png=false,stream=false;
    u32 a=1,b=0;

    ~ImageWriter() {
        if (file) fclose(file);
        if (!temporary.empty()) {
#if defined(_WIN32)
            _wremove(temporary.c_str());
#else
            remove(temporary.c_str());
#endif
        }
    }

    static void be(u8* p,u32 v) {
        p[0]=u8(v>>24); p[1]=u8(v>>16); p[2]=u8(v>>8); p[3]=u8(v);
    }
    bool bytes(const void* data,size_t n) {
        return n==0 || fwrite(data,1,n,file)==n;
    }
    bool chunk(const char* type,const u8* data,u32 n) {
        u8 length[4],crc[4];
        be(length,n);
        u32 sum=SDL_crc32(0,type,4);
        if (n) sum=SDL_crc32(sum,data,n);
        be(crc,sum);
        return bytes(length,4) && bytes(type,4) && bytes(data,n) && bytes(crc,4);
    }
    bool header() {
        const u8 signature[]={137,80,78,71,13,10,26,10};
        u8 h[13]={};
        be(h,size.w); be(h+4,size.h);
        h[8]=8; h[9]=6;
        const u8 zlib[]={0x78,0x01};
        return bytes(signature,8) && chunk("IHDR",h,13) && chunk("IDAT",zlib,2);
    }

    Texts open(PATH_CHAR* path,v2i dimensions) {
        destination=path;
        size=dimensions;
        std::basic_string<PATH_CHAR> name(path);
        auto dot=name.find_last_of('.');
        if (dot==name.npos) return TXT_dialog_file_name_missing_extension_n;
        auto extension=name.substr(dot+1);
        for (auto& c:extension) c=PATH_TOLOWER(c);
        png=extension==TO_PATH_STR("png");
        if (!png && extension!=TO_PATH_STR("jpg") && extension!=TO_PATH_STR("jpeg"))
            return TXT_dialog_file_extension_not_handled_by_milton_n;
        u64 area=u64(size.w)*size.h;
        if (!png && area>(1ull<<27)) return TXT_export_large_jpeg;
        stream=png && area>(1ull<<24);
        // Replace an existing image only after all rows and the trailer
        // have been written and the temporary file has closed successfully.
        for (int i=0;i<16 && !file;++i) {
            name.push_back('~');
            file=platform_fopen(name.c_str(),TO_PATH_STR("wbx"));
        }
        if (!file) return TXT_dialog_could_not_open_file;
        temporary=name;
        if (stream && !header()) return TXT_dialog_unknown_error_when_writing_to_file;
        return TXT_Count;
    }

    bool rows(u8* pixels,int count) {
        if (!file || written+count>size.h) return false;
        if (!stream) {
            if (count!=size.h) return false;
            int ok=png ? stbi_write_png_to_func(write_func,&file,size.w,size.h,4,pixels,0)
                       : tje_encode_with_func(write_func,&file,3,size.w,size.h,4,pixels);
            written=count;
            return ok && file && !ferror(file);
        }
        int width=size.w*4;
        std::vector<u8> row(1+width);
        for (int y=0;y<count;++y) {
            memcpy(row.data()+1,pixels+size_t(y)*width,width);
            for (u8 value:row) {
                a+=value; if (a>=65521) a-=65521;
                b+=a; if (b>=65521) b-=65521;
            }
            for (int x=0;x<=width;) {
                int n=min(65535,width+1-x);
                bool last=written+1==size.h && x+n==width+1;
                u8 block[]={u8(last),u8(n),u8(n>>8),u8(~n),u8((65535-n)>>8)};
                if (!chunk("IDAT",block,5) || !chunk("IDAT",row.data()+x,n)) return false;
                x+=n;
            }
            ++written;
        }
        return true;
    }

    bool finish() {
        if (!file || written!=size.h) return false;
        u8 sum[4];
        be(sum,(b<<16)|a);
        if (stream && (!chunk("IDAT",sum,4) || !chunk("IEND",nullptr,0))) return false;
        int result=fclose(file);
        file=nullptr;
        if (result || !platform_move_file(temporary.data(),destination)) return false;
        temporary.clear();
        return true;
    }
};
