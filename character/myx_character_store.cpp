/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_character_store.h"
#include "myx_character.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "myx_platform_storage.h"
#include "myx_platform_services.h"

namespace {

void slot_path(char *out, size_t cap, const char *dir, int slot) {
    std::snprintf(out, cap, "%s/slot_%d.myxc", dir, slot);
}

void active_path(char *out, size_t cap, const char *dir) {
    std::snprintf(out, cap, "%s/active.txt", dir);
}

} /* namespace */

struct myx_character_store {
    char dir[1024];
    myx::PlatformStorage *storage = nullptr;
};

extern "C" {

myx_character_store *myx_character_store_open(const char *dir) {
    if (!dir) return nullptr;
    myx_character_store *s = (myx_character_store *)std::malloc(sizeof(*s));
    if (!s) return nullptr;
    std::snprintf(s->dir, sizeof(s->dir), "%s", dir);
    s->storage = const_cast<myx::PlatformStorage*>(myx::platform_services().storage);
    if (s->storage) s->storage->create_directory(s->dir);
    char ap[1100]; active_path(ap, sizeof(ap), s->dir);
    if (s->storage && s->storage->write_file(ap, "0\n", 2)) { /* default active */ }
    else { std::ofstream f(ap); if (f) f << "0\n"; }
    return s;
}

void myx_character_store_close(myx_character_store *s) { std::free(s); }

int myx_character_store_count(const myx_character_store *s) {
    if (!s) return 0;
    int n = 0;
    std::vector<std::string> names;
    if (s->storage && s->storage->list_directory(s->dir, names)) {
        for (const std::string &name : names) {
            if (name.empty() || name[0]=='.') continue;
            if (name.rfind("slot_",0)==0 && name.find(".myxc")!=std::string::npos) n++;
        }
        return n;
    }
    for (int i=0;i<MYX_CHARACTER_SLOTS;i++){ char p[1100]; slot_path(p,sizeof(p),s->dir,i); std::ifstream f(p); if(f) n++; }
    return n;
}

int myx_character_store_active(const myx_character_store *s) {
    if(!s) return -1;
    char ap[1100]; active_path(ap,sizeof(ap),s->dir); int a=-1;
    if(s->storage){ std::vector<uint8_t> d; if(s->storage->read_file(ap,d)&&!d.empty()){ char b[64]; std::snprintf(b,sizeof(b),"%.*s",(int)std::min(d.size(),(size_t)63),(char*)d.data()); std::sscanf(b,"%d",&a); } }
    else { std::ifstream f(ap); if(f) f>>a; }
    if(a<0||a>=MYX_CHARACTER_SLOTS) return -1;
    return a;
}

int myx_character_store_set_active(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !s) return -1;
    char ap[1100]; active_path(ap,sizeof(ap),s->dir);
    std::string c = std::to_string(slot)+"\n";
    if(s->storage) return s->storage->write_file(ap,c.c_str(),c.size())?0:-1;
    std::ofstream f(ap); if(!f) return -1; f<<c; return 0;
}

myx_character *myx_character_store_get(myx_character_store *s, int slot) {
    if (slot<0||slot>=MYX_CHARACTER_SLOTS||!s) return nullptr;
    char p[1100]; slot_path(p,sizeof(p),s->dir,slot); std::vector<uint8_t> d;
    if(s->storage && s->storage->read_file(p,d) && !d.empty()){
        myx_character* c=nullptr; int r=myx_character_load(d.data(),d.size(),&c);
        if(!c) return myx_character_create_default();
        if(r!=0) std::fprintf(stderr,"store: slot %d corrupt (code %d)\n",slot,r);
        return c;
    }
    std::ifstream f(p,std::ios::binary); if(!f) return myx_character_create_default();
    f.seekg(0,std::ios::end); long sz=f.tellg(); f.seekg(0,std::ios::beg);
    if(sz<=0) return myx_character_create_default();
    uint8_t* buf=(uint8_t*)std::malloc((size_t)sz); if(!buf) return nullptr;
    f.read((char*)buf,sz); size_t rd=(size_t)f.gcount(); f.close();
    myx_character *c = nullptr;
    int r = myx_character_load(buf, rd, &c);
    std::free(buf);
    /* On corruption myx_character_load already yields a usable default
     * character in `c` (negative return); only allocation failure gives NULL.
     * Either way the caller receives a valid character and owns it. */
    if (!c) return myx_character_create_default();
    if (r != 0) {
        /* Corrupt slot: keep the default but report via stderr for diagnostics. */
        std::fprintf(stderr, "myx_character_store: slot %d corrupt (code %d); using default\n",
                     slot, r);
    }
    return c;
}

int myx_character_store_save(myx_character_store *s, int slot, const myx_character *c) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS || !c) return -1;
    size_t need = myx_character_serialized_size();
    uint8_t *buf = (uint8_t *)std::malloc(need);
    if (!buf) return -1;
    size_t len = 0;
    int r = myx_character_save(c, buf, need, &len);
    if (r != 0) { std::free(buf); return -1; }
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    FILE *f = std::fopen(p, "wb");
    if (!f) { std::free(buf); return -1; }
    size_t w = std::fwrite(buf, 1, len, f);
    std::fclose(f);
    std::free(buf);
    return (w == len) ? 0 : -1;
}

int myx_character_store_rename(myx_character_store *s, int slot, const char *name) {
    myx_character *c = myx_character_store_get(s, slot);
    if (!c) return -1;
    myx_character_set_name(c, name);
    int r = myx_character_store_save(s, slot, c);
    myx_character_destroy(c);
    return r;
}

int myx_character_store_duplicate(myx_character_store *s, int from_slot, int to_slot) {
    if (from_slot < 0 || from_slot >= MYX_CHARACTER_SLOTS ||
        to_slot < 0 || to_slot >= MYX_CHARACTER_SLOTS) return -1;
    myx_character *c = myx_character_store_get(s, from_slot);
    if (!c) return -1;
    int r = myx_character_store_save(s, to_slot, c);
    myx_character_destroy(c);
    return r;
}

int myx_character_store_delete(myx_character_store *s, int slot) {
    if (slot < 0 || slot >= MYX_CHARACTER_SLOTS) return -1;
    char p[1100];
    slot_path(p, sizeof(p), s->dir, slot);
    std::remove(p);
    return 0;
}

} /* extern "C" */
