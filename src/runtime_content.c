/* Offline AppContent provider for the configured base-game profile.
 * Supports listing and mounting extracted PS4 add-on (DLC) folders from
 * <user>/addcont/<title_id>/<entitlement_label> (or flat <user>/addcont/<label>),
 * ignoring region/title ID differences so cross-region DLCs mount cleanly. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "runtime.h"
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define INVALID_ID ((int32_t)0x805a1000)
#define NOT_LOADED ((int32_t)0x805a1001)
#define PARAMETER ((int32_t)0x80d90002)
#define BUSY ((int32_t)0x80d90003)
#define NOT_FOUND ((int32_t)0x80d90005)
#define MOUNT_POINT_SIZE 16
#define MAX_ADDCONT_MOUNTS 64
static unsigned refs, initialized, configured;
static uint32_t parameters[5];
static unsigned queries, lists;
void runtime_content_configure(const uint32_t values[5]) {
    if (refs || initialized || (values[0]!=1 && values[0]!=3)) {
        fputs("ERROR: invalid or late content profile\n",stderr); exit(1);
    }
    memcpy(parameters,values,sizeof(parameters)); configured=1;
}
static void require_provider(void) {
    if (!configured) { fputs("STOP: AppContent needs --content-profile\n",stderr); exit(21); }
}
/* System modules: every library this eboot imports is provided by the host
 * runtime, so loading one only tracks a reference count. AppContent (0xb4)
 * additionally requires the configured content profile. */
static unsigned module_refs[0x10000];
static ABI int32_t module_load(uint16_t id) {
    if (!id) return INVALID_ID;
    if (id==0xb4) require_provider();
    if (module_refs[id]==UINT32_MAX) { fputs("STOP: module reference overflow\n",stderr); exit(21); }
    ++module_refs[id];
    if (id==0xb4) { refs=module_refs[id]; printf("Runtime: AppContent host provider loaded; references=%u\n",refs); }
    else printf("Runtime: system module 0x%x loaded (host implementation)\n",id);
    return 0;
}
static ABI int32_t module_loaded(uint16_t id) {
    if (!id) return INVALID_ID;
    return module_refs[id] ? 0 : NOT_LOADED;
}
static ABI int32_t module_unload(uint16_t id) {
    int32_t result=module_loaded(id);
    if (result) return result;
    --module_refs[id];
    if (id==0xb4) { refs=module_refs[id]; if (!refs) initialized=0; }
    return 0;
}
static void require_loaded(void) {
    require_provider();
    if (!refs) { fputs("STOP: AppContent called before module load\n",stderr); exit(21); }
}
static ABI int32_t content_init(const unsigned char *init,unsigned char *boot) {
    require_loaded();
    if (!init || !boot) return PARAMETER;
    if (initialized) return BUSY;
    /* Only the reserved-zero init profile is implemented. */
    for (unsigned i=0;i<32;++i) if (init[i]) return PARAMETER;
    memset(boot,0,40); initialized=1;
    puts("Runtime: AppContent initialized; offline base-game profile, no mounted add-ons");
    return 0;
}
static void require_initialized(void) {
    require_loaded();
    if (!initialized) { fputs("STOP: AppContent query before initialization\n",stderr); exit(21); }
}
static ABI int32_t param_int(uint32_t id,int32_t *out) {
    require_initialized();
    if (id>4 || !out) return PARAMETER;
    memcpy(out,&parameters[id],4); ++queries;
    printf("Runtime: AppContent parameter %u = %d\n",id,*out);
    return 0;
}
/* SceAppContentAddcontInfo: entitlement label (16 chars + NUL), padding, download status. */
#define LABEL_SIZE 17
#define ADDON_INSTALLED 4u
typedef struct { char label[LABEL_SIZE]; char padding[3]; uint32_t status; } AddonInfo;
/* The Old Hunters (SPEXPANSIONDLC03) is always reported installed (BB_DLC=0 turns it off): no
 * add-on data is mounted, it needs only the entitlement, its data ships with patch 1.09. Other
 * add-ons are the folders <user>/addcont/<title id>/<entitlement label> (shadPS4's layout), each
 * reported as installed. Without a list the count is returned, with one at most capacity entries
 * are written. Never touch unused list slots. */
#define OLD_HUNTERS "SPEXPANSIONDLC03"
static void addon_add(void *list,uint32_t capacity,uint32_t *count,const char *label) {
    if (list && capacity) {
        if (*count>=capacity) return;
        AddonInfo info;
        memset(&info,'\0',sizeof(info)); memcpy(info.label,label,strlen(label));
        info.status=ADDON_INSTALLED;
        memcpy((unsigned char *)list+(size_t)*count*sizeof(info),&info,sizeof(info));
    }
    ++*count;
}
static pthread_mutex_t addcont_lock=PTHREAD_MUTEX_INITIALIZER;
typedef struct {
    int used;
    unsigned refcount;
    char label[LABEL_SIZE];
    char point[MOUNT_POINT_SIZE];
} AddonMountSlot;
static AddonMountSlot addcont_slots[MAX_ADDCONT_MOUNTS];
static unsigned mounts_ok, unmounts_ok;

static int label_valid(const char *s) {
    if (!s || !s[0] || s[0]=='.') return 0;
    size_t n=strnlen(s,LABEL_SIZE);
    if (n==0 || n>=LABEL_SIZE) return 0;
    for (size_t i=0;i<n;++i) if (s[i]=='/' || s[i]=='\\') return 0;
    return 1;
}
/* Find extracted DLC folder under <user>/addcont/<any_title>/<label> or <user>/addcont/<label>. */
static int find_addon_host_dir(const char *label,char *out,size_t out_sz) {
    if (!label_valid(label)) return 0;
    char root[4096];
    snprintf(root,sizeof(root),"%s/addcont",runtime_file_user_dir());
    /* First search shadPS4 layout: <user>/addcont/<title_id>/<label> (any region/title ID). */
    DIR *titles=opendir(root);
    if (titles) {
        for (struct dirent *t;(t=readdir(titles));) {
            if (t->d_name[0]=='.') continue;
            struct stat st;
            char cand[4096];
            if ((size_t)snprintf(cand,sizeof(cand),"%s/%s/%s",root,t->d_name,label)<sizeof(cand) &&
                !stat(cand,&st) && S_ISDIR(st.st_mode)) {
                closedir(titles);
                if ((size_t)snprintf(out,out_sz,"%s",cand)>=out_sz) return 0;
                return 1;
            }
        }
        closedir(titles);
    }
    /* Fallback flat layout: <user>/addcont/<label>. */
    struct stat st;
    char flat[4096];
    if ((size_t)snprintf(flat,sizeof(flat),"%s/%s",root,label)<sizeof(flat) &&
        !stat(flat,&st) && S_ISDIR(st.st_mode)) {
        if ((size_t)snprintf(out,out_sz,"%s",flat)>=out_sz) return 0;
        return 1;
    }
    return 0;
}
static int addon_seen_contains(char seen[][LABEL_SIZE],uint32_t seen_count,const char *label) {
    for (uint32_t i=0;i<seen_count;++i) if (!strcmp(seen[i],label)) return 1;
    return 0;
}
static ABI int32_t addon_list(uint32_t service,void *list,uint32_t capacity,uint32_t *hits) {
    require_initialized();
    if (service) { fputs("STOP: nonzero AppContent service label unsupported\n",stderr); exit(21); }
    if ((!capacity || !list) && !hits) return PARAMETER;
    const char *dlc=getenv("BB_DLC");
    int builtin=!dlc || strcmp(dlc,"0");
    uint32_t count=0;
    char seen[256][LABEL_SIZE];
    uint32_t seen_count=0;
    if (builtin) {
        addon_add(list,capacity,&count,OLD_HUNTERS);
        snprintf(seen[seen_count++],LABEL_SIZE,"%s",OLD_HUNTERS);
    }
    char root[4096];
    snprintf(root,sizeof(root),"%s/addcont",runtime_file_user_dir());
    DIR *titles=opendir(root);
    for (struct dirent *t; titles && (t=readdir(titles));) {
        if (t->d_name[0]=='.') continue;
        struct stat tst;
        if (fstatat(dirfd(titles),t->d_name,&tst,0) || !S_ISDIR(tst.st_mode)) continue;
        /* Flat <user>/addcont/<label> if directory directly contains rom/ or sce_sys/. */
        char probe_rom[4096], probe_sys[4096];
        struct stat pst;
        int is_direct = label_valid(t->d_name) &&
            (((size_t)snprintf(probe_rom,sizeof(probe_rom),"%s/%s/rom",root,t->d_name)<sizeof(probe_rom) && !stat(probe_rom,&pst) && S_ISDIR(pst.st_mode)) ||
             ((size_t)snprintf(probe_sys,sizeof(probe_sys),"%s/%s/sce_sys",root,t->d_name)<sizeof(probe_sys) && !stat(probe_sys,&pst) && S_ISDIR(pst.st_mode)));
        if (is_direct) {
            if (!addon_seen_contains(seen,seen_count,t->d_name)) {
                addon_add(list,capacity,&count,t->d_name);
                if (seen_count<256) snprintf(seen[seen_count++],LABEL_SIZE,"%s",t->d_name);
            }
            continue;
        }
        int title=openat(dirfd(titles),t->d_name,O_RDONLY|O_DIRECTORY);
        DIR *labels=title>=0 ? fdopendir(title) : NULL;
        if (!labels && title>=0) close(title);
        for (struct dirent *l; labels && (l=readdir(labels));) {
            struct stat entry;
            if (!label_valid(l->d_name) || addon_seen_contains(seen,seen_count,l->d_name) ||
                fstatat(dirfd(labels),l->d_name,&entry,0) || !S_ISDIR(entry.st_mode)) continue;
            addon_add(list,capacity,&count,l->d_name);
            if (seen_count<256) snprintf(seen[seen_count++],LABEL_SIZE,"%s",l->d_name);
        }
        if (labels) closedir(labels);
    }
    if (titles) closedir(titles);
    if (hits) *hits=count;
    if (count) printf("Runtime: AppContent add-ons reported installed (%s%s): %u\n",builtin ? "The Old Hunters, " : "",root,(unsigned)count);
    ++lists; return 0;
}
static ABI int32_t addon_mount(uint32_t service,const char *entitlement,char *mount_point) {
    require_initialized();
    if (service) return PARAMETER;
    if (!entitlement || !mount_point) return PARAMETER;
    char label[LABEL_SIZE];
    memset(label,0,sizeof(label));
    memcpy(label,entitlement,LABEL_SIZE-1);
    if (!label_valid(label)) return PARAMETER;

    char host[4096];
    if (!find_addon_host_dir(label,host,sizeof(host))) {
        fprintf(stderr,"Runtime: AppContent mount '%s' failed: folder not found under %s/addcont\n",label,runtime_file_user_dir());
        return NOT_FOUND;
    }

    pthread_mutex_lock(&addcont_lock);
    /* If already mounted, reuse the mount point cleanly and bump refcount. */
    for (unsigned i=0;i<MAX_ADDCONT_MOUNTS;++i) {
        if (addcont_slots[i].used && !strcmp(addcont_slots[i].label,label)) {
            ++addcont_slots[i].refcount;
            memset(mount_point,0,MOUNT_POINT_SIZE);
            snprintf(mount_point,MOUNT_POINT_SIZE,"%s",addcont_slots[i].point);
            ++mounts_ok;
            pthread_mutex_unlock(&addcont_lock);
            return 0;
        }
    }
    int slot=-1;
    for (unsigned i=0;i<MAX_ADDCONT_MOUNTS;++i) {
        if (!addcont_slots[i].used) { slot=(int)i; break; }
    }
    if (slot<0) {
        pthread_mutex_unlock(&addcont_lock);
        fprintf(stderr,"Runtime: AppContent mount '%s' failed: no free addcont slot\n",label);
        return BUSY;
    }
    char point[MOUNT_POINT_SIZE];
    snprintf(point,sizeof(point),"/addcont%d",slot);
    if (runtime_file_mount(point,host)!=0) {
        pthread_mutex_unlock(&addcont_lock);
        fprintf(stderr,"Runtime: AppContent mount '%s' -> %s failed in runtime_file_mount\n",label,point);
        return BUSY;
    }
    addcont_slots[slot].used=1;
    addcont_slots[slot].refcount=1;
    snprintf(addcont_slots[slot].label,LABEL_SIZE,"%s",label);
    snprintf(addcont_slots[slot].point,MOUNT_POINT_SIZE,"%s",point);
    memset(mount_point,0,MOUNT_POINT_SIZE);
    snprintf(mount_point,MOUNT_POINT_SIZE,"%s",point);
    ++mounts_ok;
    pthread_mutex_unlock(&addcont_lock);
    printf("Runtime: AppContent mounted '%s' -> %s (%s)\n",label,point,host);
    return 0;
}
static ABI int32_t addon_unmount(const char *mount_point) {
    require_initialized();
    if (!mount_point || !mount_point[0]) return PARAMETER;
    char point[MOUNT_POINT_SIZE];
    memset(point,0,sizeof(point));
    memcpy(point,mount_point,MOUNT_POINT_SIZE-1);

    pthread_mutex_lock(&addcont_lock);
    for (unsigned i=0;i<MAX_ADDCONT_MOUNTS;++i) {
        if (addcont_slots[i].used && !strcmp(addcont_slots[i].point,point)) {
            if (addcont_slots[i].refcount>1) {
                --addcont_slots[i].refcount;
            } else {
                runtime_file_unmount(point);
                addcont_slots[i].used=0;
                addcont_slots[i].refcount=0;
                addcont_slots[i].label[0]=0;
                addcont_slots[i].point[0]=0;
            }
            ++unmounts_ok;
            pthread_mutex_unlock(&addcont_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&addcont_lock);
    return 0;
}
static int nid_is(const char *name,const char *stem11) {
    return !strncmp(name,stem11,11) && name[11]=='#';
}
uintptr_t runtime_content_resolve(const char *name) {
    if (!strcmp(name,"g8cM39EUZ6o#M#N")) return (uintptr_t)module_load;
    if (!strcmp(name,"fMP5NHUOaMk#M#N")) return (uintptr_t)module_loaded;
    if (!strcmp(name,"eR2bZFAAU0Q#M#N")) return (uintptr_t)module_unload;
    if (nid_is(name,"R9lA82OraNs")) return (uintptr_t)content_init;
    if (nid_is(name,"99b82IKXpH4")) return (uintptr_t)param_int;
    if (nid_is(name,"xnd8BJzAxmk")) return (uintptr_t)addon_list;
    if (nid_is(name,"VANhIWcqYak")) return (uintptr_t)addon_mount;
    if (nid_is(name,"3rHWaV-1KC4")) return (uintptr_t)addon_unmount;
    return 0;
}
void runtime_content_report(void) {
    printf("Runtime: AppContent references=%u, initialized=%u, parameter queries=%u, list queries=%u, mounts=%u, unmounts=%u\n",refs,initialized,queries,lists,mounts_ok,unmounts_ok);
}
