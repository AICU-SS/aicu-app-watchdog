// storage_file.c — 锚点文件后端（标准 C FILE*，零平台依赖）。
// 母版位置：主仓 impl/seal/。来源：aicu-app-cane fw/src/envelope.c 的
//   _file_load / _file_save / _file_close + cv_anchor_file_open 创世逻辑。
//
// 二进制布局：直接落盘 aicu_seal_anchor_t（本平台自然对齐，48B）。
//   与 cane 既有 anchor.bin / fsm_anchor.bin / sim_anchor.bin（均 48B）二进制兼容，
//   因此替换后端**不会**让已存在的锚点文件失效。
//   跨平台迁移（大小端/对齐不同）时的可移植读写由上层序列化负责，不在本文件范围。
#include "aicu_seal.h"

#include <stdio.h>
#include <string.h>

static int file_load(void *ctx, aicu_seal_anchor_t *anc) {
    FILE *f = (FILE *)ctx;
    if (!f || !anc) return -1;
    rewind(f);
    if (fread(anc, sizeof(*anc), 1, f) != 1) {
        /* 新文件 / 长度不足 → 创世初始化 */
        memset(anc, 0, sizeof(*anc));
    }
    return 0;
}

static int file_save(void *ctx, const aicu_seal_anchor_t *anc) {
    FILE *f = (FILE *)ctx;
    if (!f || !anc) return -1;
    rewind(f);
    if (fwrite(anc, sizeof(*anc), 1, f) != 1) return -1;
    if (fflush(f) != 0) return -1;
    return 0;
}

static void file_close(void *ctx) {
    FILE *f = (FILE *)ctx;
    if (f) fclose(f);
}

aicu_seal_backend_t aicu_seal_file_open(const char *path) {
    aicu_seal_backend_t bk;
    aicu_seal_anchor_t anc;

    bk.load  = NULL;
    bk.save  = NULL;
    bk.close = NULL;
    bk.ctx   = NULL;

    if (!path) return bk;

    bk.ctx = fopen(path, "r+b");
    if (!bk.ctx) bk.ctx = fopen(path, "w+b");   /* 文件不存在 → 创建 */
    if (!bk.ctx) return bk;                     /* 打开失败：调用方据 load==NULL 判错 */

    bk.load  = file_load;
    bk.save  = file_save;
    bk.close = file_close;

    /* 立刻确认可读写，并在创世（seq==0）时落一条全 0 锚点 */
    if (file_load(bk.ctx, &anc) == 0 && anc.chain_tail_seq == 0u
        && anc.write_pointer == 0u) {
        file_save(bk.ctx, &anc);
    }
    return bk;
}

void aicu_seal_file_close(aicu_seal_backend_t *bk) {
    if (!bk) return;
    if (bk->close && bk->ctx) bk->close(bk->ctx);
    bk->load  = NULL;
    bk->save  = NULL;
    bk->close = NULL;
    bk->ctx   = NULL;
}
