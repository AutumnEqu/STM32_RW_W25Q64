/*
 * 基于 SFUD 的可移植 W25Q64 服务层。
 *
 * 设计目标：
 *   - 本文件不包含任何 MCU / 厂商头文件，只依赖 <stdint.h> / <string.h>；
 *   - 所有硬件访问都交给 SFUD（sfud_port.c）；
 *   - 每个公开函数都做参数校验，并返回明确错误码；
 *   - 长传输自动分块，忙等待由 SFUD 负责。
 *
 * 典型用法：
 *     W25Q64_Init();
 *     W25Q64_Erase(addr, len);            // 擦除覆盖到的扇区
 *     W25Q64_Write(addr, data, len);      // 写入（目标区必须是擦除态,W25Q64_CFG.h参数可以设置检查和校验）
 *	   W25Q64_EraseWrite(addr, data, len); // 擦写(W25Q64_CFG.h参数可以设置校验)
 *     W25Q64_Read(addr, buf, len);
 *     W25Q64_Update(addr, data, len);     // 读-改-擦-写，保留同扇区其他数据(W25Q64_CFG.h参数可以设置校验)
 *	   W25Q64_Recover();				   // 上电恢复
 *	   W25Q64_SafeWrite(addr, data, len);  // 断电安全写
 *
 * 外部依赖：
 *	 - #include "Delay.h"，是重试延时的声明文件，需要提供Delay_ms(ms)，详细见 W25Q64_DELAY_MS
 *	 - 需要sfud驱动库，需要配置sfud_cfg.h和sfud_port.c这两文件，配置SPI硬件通信接口和存储芯片信息
 */

#ifndef __W25Q64_H
#define __W25Q64_H

#include <stdint.h>
#include <string.h>
#include "sfud.h"
#include "W25Q64_Cfg.h"

#include "Delay.h"

// 错误码，W25Q64_OK 为 0，其余均为正数。
typedef enum {
    W25Q64_OK = 0,
    W25Q64_ERR_PARAM = 1,       /* 空指针或非法参数                         */
    W25Q64_ERR_RANGE,           /* 地址 / 长度超出芯片容量                   */
    W25Q64_ERR_NOT_INIT,        /* 没有调用过 W25Q64_Init()                  */
    W25Q64_ERR_NOT_FOUND,       /* SFUD 没有识别到这颗 Flash                 */
    W25Q64_ERR_IO,              /* 底层读 / 写 / 擦失败                      */
    W25Q64_ERR_TIMEOUT,         /* SFUD 忙等待或 SPI 传输超时                */
    W25Q64_ERR_VERIFY,          /* 读回比较失败                              */
    W25Q64_ERR_NOT_ERASED,      /* 写入前目标区不是全 0xFF                   */
    W25Q64_ERR_NO_MEM,          /* RMW 缓冲区小于擦除粒度                    */
	W25Q64_ERR_JOURNAL,			/* 地址 / 长度在日志区                       */
} w25q64_err_t;

// Flash 的基本几何信息。
typedef struct {
    uint32_t capacity;          /* 总容量（字节），例如 8388608              */
    uint32_t erase_size;        /* 最小擦除单位（字节），例如 4096           */
    uint16_t page_size;         /* 编程页大小（字节），通常是 256            */
    uint8_t  mf_id;             /* JEDEC 厂商 ID，Winbond 为 0xEF            */
    uint8_t  type_id;           /* JEDEC 类型 ID，W25Q64CV/JV 为 0x40        */
    uint8_t  capacity_id;       /* JEDEC 容量 ID，8MB 为 0x17                */
} w25q64_info_t;

/* 安全写记录头；
 * CRC 只覆盖 magic/seq/target/length 这 16 字节和镜像；
 * commit/done 是后编程的标记，不参与 CRC。 */
typedef struct {
    uint32_t magic;         // W25Q64_WAL_MAGIC 
    uint32_t seq;           // 记录最新序号
    uint32_t target;        // 目标扇区基地址 
    uint32_t length;        // 镜像长度，固定为 W25Q64_SAFE_SECTOR_SIZE 
    uint16_t crc;           // 前 16 字节 + 镜像的 CRC16 
    uint8_t  commit;        // 0xFF：未提交；0x00：日志已完整提交 
    uint8_t  done;          // 0xFF：未写目标；0x00：目标已写入
    uint8_t  reserved[12];	// 保留
} w25q64_wal_hdr_t;


// 测试案例
void Text_W25Q64(void);


// 校验与查询

// 读回并与 data 比较，不一致返回 W25Q64_ERR_VERIFY。 
w25q64_err_t W25Q64_Verify(uint32_t addr, const uint8_t *data, uint32_t len);

// 检查 [addr, addr+len) 是否全为 0xFF。 
w25q64_err_t W25Q64_IsErased(uint32_t addr, uint32_t len);

//初始化与信息

// 默认 return W25Q64_InitEx(0);
w25q64_err_t W25Q64_Init(void);

// index根据SFUD中要读写的存储芯片的索引决定
w25q64_err_t W25Q64_InitEx(uint32_t index);

// 读取容量、擦除粒度、页大小和 JEDEC ID。
w25q64_err_t W25Q64_GetInfo(w25q64_info_t *info);


//读写函数
/* 从 addr 读 len 字节。只要范围在芯片容量内，起始地址和长度都可以不对齐。
 * 内部按 W25Q64_IO_CHUNK 分块，每块失败后最多重试 W25Q64_RETRY_TIMES 次。 */
w25q64_err_t W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len);

/* 从 addr 写 len 字节，目标区必须已经擦除（全 0xFF）：
 *   - W25Q64_CHECK_BEFORE_WRITE=1（默认）会先读一遍，发现不是全 0xFF 就返回
 *     W25Q64_ERR_NOT_ERASED，而不是像裸 NOR 那样把新旧数据按位与掉；
 *   - W25Q64_VERIFY_AFTER_WRITE=1（默认）写完后会读回比较。
 * 写入范围可以跨页、跨扇区，SFUD 内部会自动按页切分。 */
w25q64_err_t W25Q64_Write(uint32_t addr, const uint8_t *data, uint32_t len);

/* 不检查“是否已擦除”、也不做读回校验的快速写入。
 * 适合调用者已经确认目标区为擦除态的大块连续写。仍然做越界检查和重试。 */
w25q64_err_t W25Q64_WriteRaw(uint32_t addr, const uint8_t *data, uint32_t len);

/* 从 addr 写 len 字节，目标区会先擦除在写入：
 *   - W25Q64_VERIFY_AFTER_WRITE=1（默认）写完后会读回比较。
 * 同一扇区里不属于 [addr, addr+len) 的数据会丢失。
 * 写入范围可以跨页、跨扇区，SFUD 内部会自动按页切分。 */
w25q64_err_t W25Q64_EraseWrite(uint32_t addr, const uint8_t *data, uint32_t len);

/* 安全更新：读-改-擦-写，保留受影响扇区中未被 [addr, addr+len) 覆盖的字节。
 *   - 部分扇区:更新需要 W25Q64_RMW_BUF_SIZE >= 擦除粒度；
 *   - 整扇区:更新直接擦除后写入，不需要缓冲区；
 *   -  */
w25q64_err_t W25Q64_Update(uint32_t addr, const uint8_t *data, uint32_t len);



// 擦除函数
/* 擦除覆盖 [addr, addr+len) 的所有扇区。SFUD 会向外取整到扇区边界 
 * 把 W25Q64_VERIFY_AFTER_ERASE 置 1 可以擦完后读回确认全 0xFF。 */
w25q64_err_t W25Q64_Erase(uint32_t addr, uint32_t len);

/* 整片擦除（0xC7）。W25Q64 可能要几十秒。 */
w25q64_err_t W25Q64_ChipErase(void);


#if (W25Q64_SAFE_JOURNAL_START != 0)
// 断电安全写（redo 日志）
/* 上电恢复：扫描芯片末尾的日志区，如果发现“已提交但没有写入目标”的记录，
 * 就把日志里的新扇区镜像重放到目标扇区。
 * W25Q64_Init() 在 W25Q64_SAFE_JOURNAL_START!=0 时会自动调用一次，也可以手动调用。 */
w25q64_err_t W25Q64_Recover(void);

/* 断电安全写：把 [addr, addr+len) 写入目标扇区。
 * - addr 和 len 必须落在同一个 W25Q64_SAFE_SECTOR_SIZE（4KB）扇区内；
 * - 同扇区里没有被覆盖的数据会先读出来，和新数据一起写回，邻居数据不受影响；
 * - 写目标之前先把“目标扇区的最终镜像”写进芯片末尾的日志，
 *   日志提交后才擦写目标；写目标途中掉电，下次上电由 W25Q64_Recover() 补完。 */
w25q64_err_t W25Q64_SafeWrite(uint32_t addr, const uint8_t *data, uint32_t len);
#endif

#endif
