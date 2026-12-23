#ifndef SN_XLATE_H
#define SN_XLATE_H

#define SN_NAME 64
#define SN_MAX_ATTR 16
#define SN_MAX_BLOCKS 4
#define SN_MAX_MEMBERS 16
#define SN_MAX_TS 4

typedef struct {
    char name[SN_NAME];
    int loc;
} sn_attr;

enum { SN_T_FLOAT = 1, SN_T_VEC2, SN_T_VEC3, SN_T_VEC4, SN_T_INT, SN_T_MAT4 };

typedef struct {
    char name[SN_NAME];
    char glname[SN_NAME + 8];
    int type;
    int count;
    int offset;
    int stride;
    int packed;
} sn_member;

typedef struct {
    char name[SN_NAME];
    int nmem;
    sn_member mem[SN_MAX_MEMBERS];
} sn_block;

typedef struct {
    char *src;
    int es3;
    int nattr;
    sn_attr attr[SN_MAX_ATTR];
    int nblock;
    sn_block block[SN_MAX_BLOCKS];
    int nts;
    char ts[SN_MAX_TS][SN_NAME];
    char err[256];
} sn_xlate;

int sn_translate(const char *in, int fragment, int fs_highp, sn_xlate *out);
void sn_xlate_free(sn_xlate *x);

#endif
