// SPDX-License-Identifier: GPL-3.0-or-later
#include <unordered_map>
#include <unordered_set>

// MLT 22 wraps the original layout version. Only sample arrays change.
// Split each array into blocks of 4096 elements (last block may be short).
// Each header is [byte count or high-bit dictionary index, checksum].
// Equal byte counts mean raw data. Shorter blocks use unsigned varints:
// zigzag coordinate deltas, or XOR of consecutive IEEE float bit patterns.
// The dictionary spans strokes and masks. Reset before inserting a literal
// that would exceed either limit. References never insert another entry.
struct GeometryCodec {
    static constexpr u32 block=4096, reference=0x80000000u;
    static constexpr size_t window=32*1024*1024, entries=65536;
    struct Literal { u32 offset, size; };
    std::vector<Literal> literals;
    std::vector<u8> dictionary, payload;
    std::unordered_map<u32,u32> lookup;
    u64 bytes=0;
    bool compact=false;

    static u32 checksum(const u8* p,u32 size) {
        u32 value=2166136261u;
        for (u32 i=0;i<size;++i) value=(value^p[i])*16777619u;
        return value;
    }

    void add(const u8* data,u32 size) {
        if (dictionary.size()+size>window || literals.size()==entries) {
            dictionary.clear();
            literals.clear();
            lookup.clear();
        }
        literals.push_back({u32(dictionary.size()),size});
        dictionary.insert(dictionary.end(),data,data+size);
    }

    template<class Word>
    void encode(const u8* data,u32 size) {
        Word previous[2]{};
        payload.clear();
        for (u32 i=0;i<size;i+=sizeof(Word)) {
            Word v;
            memcpy(&v,data+i,sizeof(v));
            auto& last=previous[sizeof(Word)==8 ? (i/8)%2 : 0];
            Word delta=v^last;
            if (sizeof(Word)==8) {
                delta=v-last;
                delta=(delta<<1)^(Word(0)-(delta>>(sizeof(Word)*8-1)));
            }
            last=v;
            while (delta>=128) {
                payload.push_back(u8(delta)|128);
                delta>>=7;
            }
            payload.push_back(u8(delta));
            if (payload.size()>=size) return;
        }
    }

    template<class Word>
    bool decode(u8* data,u32 size) const {
        Word previous[2]{};
        size_t pos=0;
        for (u32 i=0;i<size;i+=sizeof(Word)) {
            Word delta=0;
            for (int shift=0;;shift+=7) {
                if (pos==payload.size() || shift>=int(sizeof(Word)*8)) return false;
                u8 digit=payload[pos++];
                if (Word(digit&127)>(~Word(0)>>shift)) return false;
                delta|=Word(digit&127)<<shift;
                if (!(digit&128)) break;
            }
            auto& last=previous[sizeof(Word)==8 ? (i/8)%2 : 0];
            if (sizeof(Word)==8) last+=(delta>>1)^(Word(0)-(delta&1));
            else last^=delta;
            memcpy(data+i,&last,sizeof(last));
        }
        return pos==payload.size();
    }

    // A null output runs the identical size calculation for Optimize.
    template<class T>
    bool write(FILE* file,const T* data,i32 count) {
        static_assert(sizeof(T)==16 || sizeof(T)==4);
        if (!compact) {
            bytes+=sizeof(T)*count;
            return !file || write_data(data,sizeof(T),count,file);
        }
        for (i32 i=0;i<count;i+=block) {
            u32 size=(std::min)(block,u32(count-i))*sizeof(T);
            auto* p=reinterpret_cast<const u8*>(data+i);
            u32 hash=checksum(p,size);
            u32 header[]={size,hash};
            auto found=lookup.find(hash);
            if (found!=lookup.end()) {
                auto entry=literals[found->second];
                if (entry.size==size && !memcmp(dictionary.data()+entry.offset,p,size))
                    header[0]=reference|found->second;
            }
            if (!(header[0]&reference)) {
                add(p,size);
                lookup[hash]=u32(literals.size()-1);
                if (sizeof(T)==16) encode<u64>(p,size);
                else encode<u32>(p,size);
                if (payload.size()<size) {
                    header[0]=u32(payload.size());
                    p=payload.data();
                }
            }
            u32 length=header[0]&reference ? 0 : header[0];
            bytes+=sizeof(header)+length;
            if (file && (!write_data(header,sizeof(header),1,file) ||
                (length && !write_data(p,1,length,file)))) return false;
        }
        return true;
    }

    template<class T>
    bool read(FILE* file,T* data,i32 count) {
        if (!compact) return fread_checked(data,sizeof(T),count,file);
        for (i32 i=0;i<count;i+=block) {
            u32 size=(std::min)(block,u32(count-i))*sizeof(T);
            auto* p=reinterpret_cast<u8*>(data+i);
            u32 header[2];
            if (!fread_checked(header,sizeof(header),1,file)) return false;
            u32 length=header[0];
            if (length&reference) {
                u32 index=length^reference;
                if (index>=literals.size() || literals[index].size!=size) return false;
                memcpy(p,dictionary.data()+literals[index].offset,size);
            } else {
                if (!length || length>size) return false;
                if (length==size) {
                    if (!fread_checked(p,1,size,file)) return false;
                } else {
                    payload.resize(length);
                    if (!fread_checked(payload.data(),1,length,file)) return false;
                    if (!(sizeof(T)==16 ? decode<u64>(p,size) : decode<u32>(p,size))) return false;
                }
                add(p,size);
            }
            if (checksum(p,size)!=header[1]) return false;
        }
        return true;
    }
};

// Preserve the envelope even when edits shrink a drawing below the threshold.
struct ExistingDrawing {
    u32 version=0;
    bool compact=false, animated=false, inaccessible=false;

    explicit ExistingDrawing(PATH_CHAR* path) {
        if (!path || !*path) return;
        auto* f=platform_fopen(path,TO_PATH_STR("rb"));
        if (!f) {
            inaccessible=persist_path_exists(path);
            return;
        }
        u32 header[2]{};
        if (fread(header,sizeof(header),1,f)==1 && header[0]==MILTON_MAGIC_NUMBER) {
            version=header[1];
            animated=version==MLT_VERSION_ANIMATION;
            if (animated && fread(&version,4,1,f)!=1) inaccessible=true;
            compact=version==MLT_VERSION_COMPACT;
            if (compact && fread(&version,sizeof(version),1,f)!=1) inaccessible=true;
        }
        inaccessible|=ferror(f)!=0;
        fclose(f);
    }
};

// Keep small drawings readable by older releases. Count the serialized
// geometry, including reachable mask chains, without visiting unused masks.
static bool compact_geometry(CanvasState* canvas)
{
    i64 bytes=0;
    std::unordered_set<StrokeMask*> masks;
    for (auto* l=canvas->root_layer;l;l=l->next) {
        for (i64 i=0;i<l->strokes.count;++i) {
            auto* s=get(&l->strokes,i);
            bytes+=i64(s->num_points)*(s->angles ? 24 : 20);
            for (auto* m=s->mask;m && masks.insert(m).second;m=m->parent)
                bytes+=i64(m->count)*16;
            if (bytes>=65536) return true;
        }
    }
    return false;
}
