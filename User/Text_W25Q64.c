/*
 * W25Q64 服务层的测试程序。
 *
 * 覆盖场景：
 *   - 初始化、芯片信息、越界 / 空指针 / 零长度参数；
 *   - 擦除 -> 确认擦除 -> 写入 -> 读回比较；
 *   - 单扇区部分更新、整扇区快路径、跨扇区更新（RMW 邻居保全）；
 *   - 非页对齐跨页写入，以及 1000 / 5000 字节的跨块、跨扇区读写；
 *   - Verify 成功 / 失败、WriteRaw、0x00 / 0xFF / 0x55 / 0xAA pattern；
 *   - 断电安全写（redo 日志）：邻居保全、参数边界、15 槽位轮转；
 *   - 可选整片擦除（把 TEST_CHIP_ERASE 置 1）。
 *
 * 结果通过 USART1（9600 8N1）打印，最终结论显示在 OLED 上。
 */
 
#include "stm32f10x.h"
#include "OLED.h"
#include "Serial.h"
#include "W25Q64.h"

#include <stdio.h>
#include <string.h>

/* 各测试占用的扇区，互不重叠。 */
#define SECTOR_ADDR   0x001000u     /* 基本擦写、单扇区更新、跨页写 */
#define SECTOR2_ADDR  0x002000u
#define XSECT_ADDR    0x003000u     /* 跨扇区更新：0x003FF0 起 32 字节 */
#define FULL_ADDR     0x005000u     /* 整扇区快路径 + 部分扇区 RMW */
#define BIG_ADDR      0x006000u     /* 1000 / 5000 字节分块 */
#define RAW_ADDR      0x008000u     /* WriteRaw */
#define PATTERN_ADDR  0x009000u     /* 0x00 / 0xFF / 0x55 / 0xAA */
#define SAFE_ADDR     0x00A000u     /* 断电安全写，日志区在芯片末尾，不能和它重叠 */

/* 整片擦除耗时几十秒，并会清掉前面所有测试数据。
 * 需要验证 0xC7 时把下面改成 1（或 -DTEST_CHIP_ERASE=1）。 */
#ifndef TEST_CHIP_ERASE
#define TEST_CHIP_ERASE  0
#endif

static uint8_t wr_buf[256];
static uint8_t rd_buf[256];
static uint8_t page_wr[300];
static uint8_t page_rd[300];
static uint8_t big_buf[5000];       /* 分块 / 跨扇区测试用的数据源 */
static int failures;

/* 测试 pattern：同一偏移总是得到同一字节，便于按公式校验大块数据。 */
static uint8_t test_pattern(uint32_t off)
{
    return (uint8_t)((off * 7u) ^ (off >> 8) ^ 0x5Au);
}

/* 比较 Flash 中 addr 起的 len 字节与 data 是否一致，按 256 字节分块读。 */
static int compare_region(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t off = 0;

    while (off < len) {
        uint32_t chunk = (len - off > sizeof(rd_buf)) ? (uint32_t)sizeof(rd_buf) : (len - off);

        if (W25Q64_Read(addr + off, rd_buf, chunk) != W25Q64_OK) {
            return 0;
        }
        if (memcmp(rd_buf, data + off, chunk) != 0) {
            return 0;
        }
        off += chunk;
    }
    return 1;
}

/* 用 test_pattern 填充 [addr, addr+len)，按 256 字节分块写（调用前需已擦除）。 */
static int fill_pattern(uint32_t addr, uint32_t len)
{
    uint32_t off = 0;

    while (off < len) {
        uint32_t chunk = (len - off > sizeof(wr_buf)) ? (uint32_t)sizeof(wr_buf) : (len - off);
        uint32_t i;

        for (i = 0; i < chunk; i++) {
            wr_buf[i] = test_pattern(off + i);
        }
        if (W25Q64_Write(addr + off, wr_buf, chunk) != W25Q64_OK) {
            return 0;
        }
        off += chunk;
    }
    return 1;
}

/* 逐字节校验 [addr, addr+len) 等于 test_pattern，
 * 其中 [patch_off, patch_off+patch_len) 这一段应等于 patch 的内容。 */
static int verify_pattern_range(uint32_t addr, uint32_t len,
                                uint32_t patch_off, const uint8_t *patch, uint32_t patch_len)
{
    uint32_t off = 0;

    while (off < len) {
        uint32_t chunk = (len - off > sizeof(rd_buf)) ? (uint32_t)sizeof(rd_buf) : (len - off);
        uint32_t i;

        if (W25Q64_Read(addr + off, rd_buf, chunk) != W25Q64_OK) {
            return 0;
        }
        for (i = 0; i < chunk; i++) {
            uint32_t pos = off + i;
            uint8_t want = test_pattern(pos);

            if ((pos >= patch_off) && (pos < patch_off + patch_len)) {
                want = patch[pos - patch_off];
            }
            if (rd_buf[i] != want) {
                return 0;
            }
        }
        off += chunk;
    }
    return 1;
}

/* 比较 / 校验类测试失败时计数并提示。 */
static void fail_note(const char *what)
{
    failures++;
    printf("FAIL %s\r\n", what);
    OLED_Clear();
    OLED_ShowString(1, 1, "FAIL");
    OLED_ShowString(2, 1, (char *)what);
	while(1);
}

const char *W25Q64_StrError(w25q64_err_t err)
{
    switch (err) {
    case W25Q64_OK:              return "OK";
    case W25Q64_ERR_PARAM:       return "PARAM";
    case W25Q64_ERR_RANGE:       return "RANGE";
    case W25Q64_ERR_NOT_INIT:    return "NOT_INIT";
    case W25Q64_ERR_NOT_FOUND:   return "NOT_FOUND";
    case W25Q64_ERR_IO:          return "IO";
    case W25Q64_ERR_TIMEOUT:     return "TIMEOUT";
    case W25Q64_ERR_VERIFY:      return "VERIFY";
    case W25Q64_ERR_NOT_ERASED:  return "NOT_ERASED";
    case W25Q64_ERR_NO_MEM:      return "NO_MEM";
	case W25Q64_ERR_JOURNAL:     return "JOURNAL";
    default:                     return "UNKNOWN";
    }
}

/* 比较实际错误码和期望错误码，并打印结果。 */
static void expect(const char *name, w25q64_err_t got, w25q64_err_t want)
{
    if (got == want) {
        printf("PASS %s\r\n", name);
        OLED_Clear();
        OLED_ShowString(1, 1, "PASS:");
        OLED_ShowString(1, 6, (char *)name);
    } else {
        failures++;
        printf("FAIL %s : got %s, want %s\r\n",
               name, W25Q64_StrError(got), W25Q64_StrError(want));
        OLED_Clear();
        OLED_ShowString(1, 1, "FAIL ");
        OLED_ShowString(1, 6, (char *)name);
        OLED_ShowString(2, 1, "got: ");
        OLED_ShowString(2, 6, (char *)W25Q64_StrError(got));
        OLED_ShowString(3, 1, "want: ");
        OLED_ShowString(3, 7, (char *)W25Q64_StrError(want));
		while(1);
    }
}


void Text_W25Q64(void)
{
    w25q64_info_t info;
    w25q64_err_t err;
    uint32_t i;
    uint32_t p;
    uint32_t journal_addr;
    uint32_t last_user_sector;
    uint8_t j_before[16];
    uint8_t upd[32];
    uint8_t expected[256];
    static const uint8_t upd8[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    static const uint8_t pats[4] = {0x00, 0xFF, 0x55, 0xAA};
    static const char *const pat_names[4] = {"pat 00", "pat FF", "pat 55", "pat AA"};

    OLED_Init();
    Serial_Init();                      /* SFUD 日志使用 printf，必须先初始化串口 */

    err = W25Q64_Init();
    if (err != W25Q64_OK) {
        printf("W25Q64_Init: %s\r\n", W25Q64_StrError(err));
        OLED_ShowString(1, 1, "INIT ERR");
        while (1) {}
    }

    /* 0. 芯片信息 */
    expect("GetInfo", W25Q64_GetInfo(&info), W25Q64_OK);
    printf("cap=%08X erase=%X page=%X id=%02X %02X %02X\r\n",
           (unsigned int)info.capacity, (unsigned int)info.erase_size,
           (unsigned int)info.page_size, (unsigned int)info.mf_id,
           (unsigned int)info.type_id, (unsigned int)info.capacity_id);

    /* 参数边界：容量末尾、越界、地址回绕、空指针 */
    expect("last byte", W25Q64_Read(info.capacity - 1u, rd_buf, 1), W25Q64_OK);
    expect("past end", W25Q64_Read(info.capacity, rd_buf, 1), W25Q64_ERR_RANGE);
    expect("addr wrap", W25Q64_Read(0xFFFFFFF0u, rd_buf, 0x100), W25Q64_ERR_RANGE);
    expect("write end", W25Q64_Write(info.capacity - 1u, wr_buf, 2), W25Q64_ERR_RANGE);
    expect("info null", W25Q64_GetInfo(NULL), W25Q64_ERR_PARAM);

    /* 零长度：全部视为合法空操作，地址也不再检查 */
    expect("read 0", W25Q64_Read(0, NULL, 0), W25Q64_OK);
    expect("write 0", W25Q64_Write(0, NULL, 0), W25Q64_OK);
    expect("erase 0", W25Q64_Erase(0, 0), W25Q64_OK);
    expect("verify 0", W25Q64_Verify(0, NULL, 0), W25Q64_OK);
    expect("update 0", W25Q64_Update(0, NULL, 0), W25Q64_OK);
    expect("cap read 0", W25Q64_Read(info.capacity, NULL, 0), W25Q64_OK);

    /* 1. 非法参数必须被拒绝 */
    expect("range check", W25Q64_Read(info.capacity, rd_buf, 1), W25Q64_ERR_RANGE);
    expect("null check", W25Q64_Write(0, NULL, 1), W25Q64_ERR_PARAM);

    /* 2. 擦除、确认擦除、写入、读回 */
    expect("erase", W25Q64_Erase(SECTOR_ADDR, 4096), W25Q64_OK);
    expect("is erased", W25Q64_IsErased(SECTOR_ADDR, 4096), W25Q64_OK);
    for (i = 0; i < sizeof(wr_buf); i++) {
        wr_buf[i] = (uint8_t)(i + 1);
    }
    expect("write", W25Q64_Write(SECTOR_ADDR, wr_buf, sizeof(wr_buf)), W25Q64_OK);

    memset(rd_buf, 0, sizeof(rd_buf));
    expect("read", W25Q64_Read(SECTOR_ADDR, rd_buf, sizeof(rd_buf)), W25Q64_OK);
    if (memcmp(wr_buf, rd_buf, sizeof(rd_buf)) != 0) {
        fail_note("read cmp");
    }

    /* 3. 更新中间的 4 个字节，其余字节必须保持不变 */
    {
        static const uint8_t cfg[4] = {0xDE, 0xAD, 0xBE, 0xEF};

        memcpy(expected, wr_buf, sizeof(expected));
        memcpy(&expected[0x40], cfg, sizeof(cfg));

        expect("update", W25Q64_Update(SECTOR_ADDR + 0x40, cfg, sizeof(cfg)), W25Q64_OK);
        memset(rd_buf, 0, sizeof(rd_buf));
        expect("RMW update", W25Q64_Read(SECTOR_ADDR, rd_buf, sizeof(rd_buf)), W25Q64_OK);
        if (memcmp(rd_buf, expected, sizeof(expected)) != 0) {
            fail_note("RMW cmp");
        }
    }

    /* 4. 从非对齐地址写 300 字节（跨过一个 256 字节页边界） */
    expect("EPtest", W25Q64_Erase(SECTOR2_ADDR, 4096), W25Q64_OK);
    for (i = 0; i < sizeof(page_wr); i++) {
        page_wr[i] = (uint8_t)(0xA0u + i);
    }
    expect("CPwrite", W25Q64_Write(SECTOR2_ADDR + 0x0F, page_wr, sizeof(page_wr)), W25Q64_OK);

    memset(page_rd, 0, sizeof(page_rd));
    expect("CPread", W25Q64_Read(SECTOR2_ADDR + 0x0F, page_rd, sizeof(page_rd)), W25Q64_OK);
    if (memcmp(page_wr, page_rd, sizeof(page_rd)) != 0) {
        fail_note("CP cmp");
    }

    /* 5. Verify：一致时通过，篡改一个字节后返回 VERIFY */
    expect("verify ok", W25Q64_Verify(SECTOR_ADDR, expected, sizeof(expected)), W25Q64_OK);
    memcpy(page_wr, expected, sizeof(wr_buf));
    page_wr[10] ^= 0xFF;
    expect("verify bad", W25Q64_Verify(SECTOR_ADDR, page_wr, sizeof(wr_buf)), W25Q64_ERR_VERIFY);

    /* 6. 写非擦除区：有 CHECK_BEFORE_WRITE 时应拒绝，而不是按位与 */
    expect("write dirty", W25Q64_Write(SECTOR_ADDR, wr_buf, sizeof(wr_buf)), W25Q64_ERR_NOT_ERASED);

    /* 7. 跨扇区更新：0x3FF0 起 32 字节，首尾两个扇区都只部分覆盖 */
    for (i = 0; i < sizeof(upd); i++) {
        upd[i] = (uint8_t)(0xC0u + i);
    }
    expect("xs erase", W25Q64_Erase(XSECT_ADDR, 8192), W25Q64_OK);
    if (!fill_pattern(XSECT_ADDR, 8192)) {
        fail_note("xs fill");
    }
    expect("xs update", W25Q64_Update(XSECT_ADDR + 0xFF0u, upd, sizeof(upd)), W25Q64_OK);
    if (!verify_pattern_range(XSECT_ADDR, 8192, 0xFF0u, upd, sizeof(upd))) {
        fail_note("xs cmp");
    }

    /* 8. 整扇区快路径 + 部分扇区 RMW：更新后整 4KB 的邻居数据都要保持 */
    for (i = 0; i < 4096u; i++) {
        big_buf[i] = test_pattern(i);
    }
    expect("FS update", W25Q64_Update(FULL_ADDR, big_buf, 4096), W25Q64_OK);
    if (!compare_region(FULL_ADDR, big_buf, 4096)) {
        fail_note("FS cmp");
    }
    expect("RMW keep", W25Q64_Update(FULL_ADDR + 0x800u, upd8, sizeof(upd8)), W25Q64_OK);
    if (!verify_pattern_range(FULL_ADDR, 4096, 0x800u, upd8, sizeof(upd8))) {
        fail_note("RMW keep cmp");
    }

    /* 9. 分块 / 跨扇区：1000 字节非对齐写，5000 字节跨两个扇区擦写 */
    for (i = 0; i < sizeof(big_buf); i++) {
        big_buf[i] = test_pattern(i ^ 0x33u);
    }
    expect("big erase", W25Q64_Erase(BIG_ADDR, 8192), W25Q64_OK);
    expect("write 1000", W25Q64_Write(BIG_ADDR + 0x40u, big_buf, 1000), W25Q64_OK);
    if (!compare_region(BIG_ADDR + 0x40u, big_buf, 1000)) {
        fail_note("1000 cmp");
    }
    expect("EW 5000", W25Q64_EraseWrite(BIG_ADDR, big_buf, 5000), W25Q64_OK);
    if (!compare_region(BIG_ADDR, big_buf, 5000)) {
        fail_note("5000 cmp");
    }

    /* 10. WriteRaw：跳过擦除检查与读回校验的快速写 */
    for (i = 0; i < sizeof(wr_buf); i++) {
        wr_buf[i] = (uint8_t)(i ^ 0x5Au);
    }
    expect("raw erase", W25Q64_Erase(RAW_ADDR, 4096), W25Q64_OK);
    expect("raw write", W25Q64_WriteRaw(RAW_ADDR, wr_buf, sizeof(wr_buf)), W25Q64_OK);
    expect("raw read", W25Q64_Read(RAW_ADDR, rd_buf, sizeof(rd_buf)), W25Q64_OK);
    if (memcmp(wr_buf, rd_buf, sizeof(rd_buf)) != 0) {
        fail_note("raw cmp");
    }

    /* 11. 数据 pattern：0x00 / 0xFF / 0x55 / 0xAA 交替写入并读回 */
    expect("pat erase", W25Q64_Erase(PATTERN_ADDR, 4096), W25Q64_OK);
    for (p = 0; p < 4u; p++) {
        memset(wr_buf, pats[p], sizeof(wr_buf));
        expect(pat_names[p],
               W25Q64_Write(PATTERN_ADDR + p * 256u, wr_buf, sizeof(wr_buf)), W25Q64_OK);
        memset(rd_buf, (uint8_t)~pats[p], sizeof(rd_buf));
        if (W25Q64_Read(PATTERN_ADDR + p * 256u, rd_buf, sizeof(rd_buf)) != W25Q64_OK) {
            fail_note("pat read");
        } else if (memcmp(wr_buf, rd_buf, sizeof(rd_buf)) != 0) {
            fail_note("pat cmp");
        }
    }

	/* 12. 断电安全写（redo 日志） */

	int safe_ok = 1;

	/* 参数边界：超过一个扇区、跨扇区 */
	expect("safe big",
		   W25Q64_SafeWrite(SAFE_ADDR, big_buf, W25Q64_SAFE_SECTOR_SIZE + 1u),
		   W25Q64_ERR_PARAM);
	expect("safe cross",
		   W25Q64_SafeWrite(SAFE_ADDR + 0xFF0u, big_buf, 32u),
		   W25Q64_ERR_PARAM);

	/* 先用普通写填满整个扇区，再用 SafeWrite 改中间 16 字节，验证邻居保全 */
	expect("safe erase", W25Q64_Erase(SAFE_ADDR, W25Q64_SAFE_SECTOR_SIZE), W25Q64_OK);
	if (!fill_pattern(SAFE_ADDR, W25Q64_SAFE_SECTOR_SIZE)) {
		fail_note("safe fill");
		safe_ok = 0;
	}
	for (i = 0; i < 16u; i++) {
		upd[i] = (uint8_t)(0xE0u + i);
	}
	expect("safe write",
		   W25Q64_SafeWrite(SAFE_ADDR + 0x100u, upd, 16u), W25Q64_OK);
	if (!verify_pattern_range(SAFE_ADDR, W25Q64_SAFE_SECTOR_SIZE, 0x100u, upd, 16u)) {
		fail_note("safe cmp");
		safe_ok = 0;
	}
	expect("safe recov", W25Q64_Recover(), W25Q64_OK);

	/* 连续写 16 次：15 个槽位用完后会触发一次日志块擦除，再从槽 0 开始 */
	if (safe_ok) {
		for (i = 0; i < 16u; i++) {
			upd[0] = (uint8_t)(0xE0u + i);
			if (W25Q64_SafeWrite(SAFE_ADDR + 0x100u, upd, 16u) != W25Q64_OK) {
				fail_note("safe rotate");
				safe_ok = 0;
				break;
			}
		}
	}
	if (safe_ok &&
		!verify_pattern_range(SAFE_ADDR, W25Q64_SAFE_SECTOR_SIZE, 0x100u, upd, 16u)) {
		fail_note("safe rot cmp");
	}
	expect("safe recov2", W25Q64_Recover(), W25Q64_OK);


	/* 13. 用户区 / 日志区边界：开启安全写后普通写/擦不能进入日志区 */

	journal_addr = info.capacity - W25Q64_SAFE_JOURNAL_SIZE;
	last_user_sector = journal_addr - W25Q64_SAFE_SECTOR_SIZE;

	expect("journal peek", W25Q64_Read(journal_addr, j_before, sizeof(j_before)), W25Q64_OK);
	expect("journal write", W25Q64_Write(journal_addr, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal write cross", W25Q64_Write(journal_addr - 16u, wr_buf, 32u),
		   W25Q64_ERR_JOURNAL);
	expect("journal raw", W25Q64_WriteRaw(journal_addr, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal erasewrite",
		   W25Q64_EraseWrite(journal_addr - 8u, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal update", W25Q64_Update(journal_addr - 8u, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal erase", W25Q64_Erase(journal_addr, W25Q64_SAFE_SECTOR_SIZE),
		   W25Q64_ERR_JOURNAL);
	expect("journal erase cross",
		   W25Q64_Erase(last_user_sector, W25Q64_SAFE_SECTOR_SIZE * 2u),
		   W25Q64_ERR_JOURNAL);
	expect("journal safewrite", W25Q64_SafeWrite(journal_addr, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal safe cross", W25Q64_SafeWrite(journal_addr - 8u, wr_buf, 16u),
		   W25Q64_ERR_JOURNAL);
	expect("journal peek2", W25Q64_Read(journal_addr, rd_buf, sizeof(j_before)), W25Q64_OK);
	if (memcmp(j_before, rd_buf, sizeof(j_before)) != 0) {
		fail_note("journal changed");
	}

	/* 用户区最后一个扇区仍然可以正常擦写和安全写 */
	expect("last user erase",
		   W25Q64_Erase(last_user_sector, W25Q64_SAFE_SECTOR_SIZE), W25Q64_OK);
	if (!fill_pattern(last_user_sector, W25Q64_SAFE_SECTOR_SIZE)) {
		fail_note("last user fill");
	}
	expect("last user safe",
		   W25Q64_SafeWrite(last_user_sector + 0x100u, upd, 16u), W25Q64_OK);
	if (!verify_pattern_range(last_user_sector, W25Q64_SAFE_SECTOR_SIZE, 0x100u, upd, 16u)) {
		fail_note("last user cmp");
	}


#if TEST_CHIP_ERASE
    /* 14. 整片擦除：放在最后，耗时较长 */
    expect("chip erase", W25Q64_ChipErase(), W25Q64_OK);
    expect("chip blank", W25Q64_IsErased(0, info.capacity), W25Q64_OK);
#endif

    OLED_Clear();
    if (failures == 0) {
        OLED_ShowString(1, 1, "W25Q64 PASS");
        printf("ALL TESTS PASSED\r\n");
    } else {
        OLED_ShowString(1, 1, "W25Q64 FAIL");
        OLED_ShowString(2, 1, "failures:");
        OLED_ShowNum(2, 10, (uint32_t)failures, 2);
        printf("%d TEST(S) FAILED\r\n", failures);
    }

    OLED_ShowString(3, 1, "id:");
    OLED_ShowHexNum(3, 4, info.mf_id, 2);
    OLED_ShowHexNum(3, 7, info.type_id, 2);
    OLED_ShowHexNum(3, 10, info.capacity_id, 2);
    OLED_ShowString(4, 1, "cap:");
    OLED_ShowHexNum(4, 5, info.capacity, 8);
}

