#include "db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"

_Static_assert(sizeof(DbHeader) == COOGLE_DB_HEADER_SIZE, "DbHeader size");
_Static_assert(sizeof(DbEntry) == 60, "DbEntry size");

typedef struct {
    unsigned char *data;
    size_t len, cap;
} ByteBuf;

static void bb_reserve(ByteBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return;
    size_t nc = b->cap ? b->cap : 4096;
    while (nc < b->len + extra) nc *= 2;
    unsigned char *nd = (unsigned char *)realloc(b->data, nc);
    if (!nd) abort();
    b->data = nd;
    b->cap = nc;
}

static uint32_t bb_append(ByteBuf *b, const void *p, size_t n) {
    bb_reserve(b, n);
    uint32_t off = (uint32_t)b->len;
    if (n) memcpy(b->data + b->len, p, n);
    b->len += n;
    return off;
}

/* ---- string interning ---- */
typedef struct {
    uint32_t *slots; /* offset + 1, 0 = empty */
    uint32_t cap;    /* power of two */
    ByteBuf *buf;
} StrIntern;

static uint32_t fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static void si_init(StrIntern *si, ByteBuf *buf, size_t expected) {
    uint32_t cap = 1024;
    while (cap < expected * 2) cap *= 2;
    si->slots = (uint32_t *)calloc(cap, sizeof(uint32_t));
    if (!si->slots) abort();
    si->cap = cap;
    si->buf = buf;
}

static void si_free(StrIntern *si) {
    free(si->slots);
    si->slots = NULL;
}

static uint32_t si_add(StrIntern *si, const char *s) {
    if (!s) s = "";
    uint32_t h = fnv1a(s) & (si->cap - 1);
    for (;;) {
        uint32_t v = si->slots[h];
        if (v == 0) break;
        uint32_t off = v - 1;
        if (strcmp((const char *)si->buf->data + off, s) == 0) return off;
        h = (h + 1) & (si->cap - 1);
    }
    uint32_t off = bb_append(si->buf, s, strlen(s) + 1);
    si->slots[h] = off + 1;
    return off;
}

bool db_write_file(const char *path, const DbBuild *build, char *err, size_t err_size) {
    ByteBuf strtab = {0}, docs = {0};
    StrIntern si;
    memset(&si, 0, sizeof(si));
    si_init(&si, &strtab, (size_t)build->nentries * 12 + 64);
    uint32_t aliases_off = si_add(&si, build->aliases_json ? build->aliases_json : "{}");
    uint32_t aliases_size = (uint32_t)strlen(build->aliases_json ? build->aliases_json : "{}") + 1;

    DbEntry *recs = (DbEntry *)calloc((size_t)(build->nentries > 0 ? build->nentries : 1), sizeof(DbEntry));
    if (!recs) abort();
    for (int i = 0; i < build->nentries; i++) {
        const DbBuildEntry *b = &build->entries[i];
        DbEntry *r = &recs[i];
        r->id_off = si_add(&si, b->id);
        r->name_off = si_add(&si, b->name);
        r->lib_off = si_add(&si, b->lib);
        r->header_off = si_add(&si, b->header);
        r->since_off = si_add(&si, b->since);
        r->sig_off = si_add(&si, b->sig);
        r->norm_sig_off = si_add(&si, b->norm_sig);
        r->summary_off = si_add(&si, b->summary);
        r->name_lower_off = si_add(&si, b->name_lower);
        r->tokens_off = si_add(&si, b->tokens);
        r->doc_off = (uint32_t)docs.len;
        r->doc_len = (uint32_t)b->doc_len;
        bb_append(&docs, b->doc, b->doc_len);
        unsigned char nul = 0;
        bb_append(&docs, &nul, 1);
        r->flags = b->flags;
        r->lib_index = b->lib_index;
        r->nparams = b->nparams;
        r->variadic = b->variadic;
        r->ownership = b->ownership;
        r->reserved = 0;
    }

    DbHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, COOGLE_DB_MAGIC, 8);
    hdr.version = COOGLE_DB_VERSION;
    hdr.nentries = (uint32_t)build->nentries;
    hdr.header_size = COOGLE_DB_HEADER_SIZE;
    hdr.strtab_off = COOGLE_DB_HEADER_SIZE;
    hdr.strtab_size = (uint32_t)strtab.len;
    hdr.entries_off = hdr.strtab_off + hdr.strtab_size;
    hdr.docs_off = hdr.entries_off + (uint32_t)((size_t)build->nentries * sizeof(DbEntry));
    hdr.docs_size = (uint32_t)docs.len;
    hdr.aliases_off = aliases_off;
    hdr.aliases_size = aliases_size;

    FILE *f = fopen(path, "wb");
    if (!f) {
        if (err) snprintf(err, err_size, "cannot open %s for writing", path);
        free(recs);
        free(strtab.data);
        free(docs.data);
        si_free(&si);
        return false;
    }
    bool ok = true;
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1) ok = false;
    if (ok && strtab.len && fwrite(strtab.data, 1, strtab.len, f) != strtab.len) ok = false;
    if (ok && build->nentries &&
        fwrite(recs, sizeof(DbEntry), (size_t)build->nentries, f) != (size_t)build->nentries) ok = false;
    if (ok && docs.len && fwrite(docs.data, 1, docs.len, f) != docs.len) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok && err) snprintf(err, err_size, "I/O error while writing %s", path);
    free(recs);
    free(strtab.data);
    free(docs.data);
    si_free(&si);
    return ok;
}

bool db_load(const char *path, CoogleDB *db, char *err, size_t err_size) {
    memset(db, 0, sizeof(*db));
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, err_size, "cannot open %s", path);
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        if (err) snprintf(err, err_size, "cannot seek %s", path);
        return false;
    }
    long sz = ftell(f);
    if (sz < (long)COOGLE_DB_HEADER_SIZE) {
        fclose(f);
        if (err) snprintf(err, err_size, "%s is too small to be a coogle.db", path);
        return false;
    }
    rewind(f);
    unsigned char *raw = (unsigned char *)malloc((size_t)sz);
    if (!raw) abort();
    if (fread(raw, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(raw);
        if (err) snprintf(err, err_size, "failed reading %s", path);
        return false;
    }
    fclose(f);
    db->raw = raw;
    db->raw_size = (size_t)sz;
    memcpy(&db->hdr, raw, sizeof(DbHeader));
    DbHeader *h = &db->hdr;
    if (memcmp(h->magic, COOGLE_DB_MAGIC, 8) != 0) {
        if (err) snprintf(err, err_size, "%s: bad magic (not a coogle.db)", path);
        db_free(db);
        return false;
    }
    if (h->version != COOGLE_DB_VERSION) {
        if (err) snprintf(err, err_size, "%s: unsupported db version %u", path, h->version);
        db_free(db);
        return false;
    }
    if (h->header_size != COOGLE_DB_HEADER_SIZE ||
        h->strtab_off + h->strtab_size > db->raw_size ||
        h->entries_off + (size_t)h->nentries * sizeof(DbEntry) > db->raw_size ||
        h->docs_off + h->docs_size > db->raw_size ||
        h->aliases_off + h->aliases_size > h->strtab_size) {
        if (err) snprintf(err, err_size, "%s: corrupt header", path);
        db_free(db);
        return false;
    }
    db->entries = (DbEntry *)malloc((size_t)(h->nentries ? h->nentries : 1) * sizeof(DbEntry));
    if (!db->entries) abort();
    if (h->nentries) memcpy(db->entries, raw + h->entries_off, (size_t)h->nentries * sizeof(DbEntry));
    for (uint32_t i = 0; i < h->nentries; i++) {
        const DbEntry *e = &db->entries[i];
        if (e->id_off >= h->strtab_size || e->name_off >= h->strtab_size ||
            e->lib_off >= h->strtab_size || e->header_off >= h->strtab_size ||
            e->since_off >= h->strtab_size || e->sig_off >= h->strtab_size ||
            e->norm_sig_off >= h->strtab_size || e->summary_off >= h->strtab_size ||
            e->name_lower_off >= h->strtab_size || e->tokens_off >= h->strtab_size ||
            (uint64_t)e->doc_off + e->doc_len + 1 > h->docs_size) {
            if (err) snprintf(err, err_size, "%s: entry %u has out-of-range offsets", path, i);
            db_free(db);
            return false;
        }
    }
    return true;
}

void db_free(CoogleDB *db) {
    if (!db) return;
    free(db->raw);
    free(db->entries);
    memset(db, 0, sizeof(*db));
}

const char *db_str(const CoogleDB *db, uint32_t off) {
    return (const char *)(db->raw + db->hdr.strtab_off + off);
}

const char *db_entry_doc(const CoogleDB *db, int index, size_t *len_out) {
    const DbEntry *e = &db->entries[index];
    if (len_out) *len_out = e->doc_len;
    return (const char *)(db->raw + db->hdr.docs_off + e->doc_off);
}

const char *db_aliases_text(const CoogleDB *db) {
    return (const char *)(db->raw + db->hdr.strtab_off + db->hdr.aliases_off);
}

const char *db_find_id(const CoogleDB *db, const char *id) {
    for (uint32_t i = 0; i < db->hdr.nentries; i++) {
        if (strcmp(db_str(db, db->entries[i].id_off), id) == 0) {
            return db_entry_doc(db, (int)i, NULL);
        }
    }
    return NULL;
}
