/* db.h - coogle.db binary index reader/writer. */
#ifndef COOGLE_DB_H
#define COOGLE_DB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COOGLE_DB_MAGIC "COOGLEDB"
#define COOGLE_DB_VERSION 1u
#define COOGLE_DB_HEADER_SIZE 72u
#define COOGLE_DB_MAX_LIBS 7

typedef struct {
    char magic[8];          /* "COOGLEDB" */
    uint32_t version;
    uint32_t nentries;
    uint32_t header_size;
    uint32_t strtab_off;
    uint32_t strtab_size;
    uint32_t entries_off;
    uint32_t docs_off;
    uint32_t docs_size;
    uint32_t aliases_off;   /* relative to strtab */
    uint32_t aliases_size;  /* includes NUL terminator */
    uint32_t reserved[6];
} DbHeader;

typedef struct {
    uint32_t id_off, name_off, lib_off, header_off, since_off;
    uint32_t sig_off, norm_sig_off, summary_off, name_lower_off, tokens_off;
    uint32_t doc_off;       /* relative to docs blob */
    uint32_t doc_len;
    uint32_t flags;
    uint32_t lib_index;
    uint8_t nparams;
    uint8_t variadic;
    uint8_t ownership;      /* 0 none, 1 owned, 2 borrowed, 3 static */
    uint8_t reserved;
} DbEntry;

/* Build-time description used by datacc. All strings must be non-NULL. */
typedef struct {
    const char *id, *name, *lib, *header, *since;
    const char *sig, *norm_sig, *summary, *name_lower, *tokens;
    const char *doc;
    size_t doc_len;
    uint32_t flags;
    uint32_t lib_index;
    uint8_t nparams, variadic, ownership;
} DbBuildEntry;

typedef struct {
    const char *aliases_json;
    DbBuildEntry *entries;
    int nentries;
} DbBuild;

/* Write coogle.db. Returns false and fills err on I/O or validation failure. */
bool db_write_file(const char *path, const DbBuild *build, char *err, size_t err_size);

typedef struct {
    DbHeader hdr;
    unsigned char *raw;
    size_t raw_size;
    DbEntry *entries;
} CoogleDB;

bool db_load(const char *path, CoogleDB *db, char *err, size_t err_size);
void db_free(CoogleDB *db);
const char *db_str(const CoogleDB *db, uint32_t off);
const char *db_entry_doc(const CoogleDB *db, int index, size_t *len_out);
const char *db_aliases_text(const CoogleDB *db);
const char *db_find_id(const CoogleDB *db, const char *id); /* returns doc or NULL */

#endif
