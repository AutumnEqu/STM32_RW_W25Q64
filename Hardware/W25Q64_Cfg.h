/*
 * W25Q64 服务层的编译期配置。
 *
 * 每个选项都可以在工程设置里覆盖
 * （Keil：Options for Target -> C/C++ -> Define，例如 W25Q64_IO_CHUNK=512）。
 */


#ifndef W25Q64_CFG_H
#define W25Q64_CFG_H


/* 单次底层读 / 写事务的字节数。
 * 调小：单次 CS 拉低时间更短、重试粒度更细，但函数调用开销更大；
 * 调大：调用次数更少，但单次阻塞时间更长。
 * 256 正好等于 W25Q64 的页大小，是默认值。 */
#ifndef W25Q64_IO_CHUNK
#define W25Q64_IO_CHUNK             256u
#endif

/* 首次失败后的重试次数（0 表示只尝试一次）。 */
#ifndef W25Q64_RETRY_TIMES
#define W25Q64_RETRY_TIMES          2u
#endif


/* 平台毫秒延时钩子，用于重试间隔。
 * STM32 工程里的典型写法：
 *     #include "Delay.h"
 *     #define W25Q64_DELAY_MS(ms)  Delay_ms(ms)
 */
#ifndef W25Q64_DELAY_MS
#define W25Q64_DELAY_MS(ms)         Delay_ms(ms)
#endif

/* 两次重试之间的延时（毫秒）。
 * 在目标板上把 W25Q64_DELAY_MS 定义成真实的延时函数（例如 Delay_ms），
 * 不定义时默认是空实现。 */
#ifndef W25Q64_RETRY_DELAY_MS
#define W25Q64_RETRY_DELAY_MS       1u
#endif

/* W25Q64_Write() 是否先检查目标区已擦除（全 0xFF）。
 * 置 0 可以省掉一次读，但写坏数据时不会报错。 */
#ifndef W25Q64_CHECK_BEFORE_WRITE
#define W25Q64_CHECK_BEFORE_WRITE   1
#endif

/* W25Q64_Write() / EraseWrite() / Update() 是否在写完后读回校验。 */
#ifndef W25Q64_VERIFY_AFTER_WRITE
#define W25Q64_VERIFY_AFTER_WRITE   1
#endif

/* W25Q64_Erase() 是否在擦完后读回确认全 0xFF。
 * 默认关闭，因为会让擦除耗时大约翻倍。 */
#ifndef W25Q64_VERIFY_AFTER_ERASE
#define W25Q64_VERIFY_AFTER_ERASE   0
#endif

/* W25Q64_Update() 用来保留部分扇区数据的缓冲区大小。
 * 缓冲区必须 >= 芯片擦除粒度（W25Q64 为 4096），这样才能更新“部分扇区”；
 * 其中整扇区更新是不依赖这个缓冲区。 */
#ifndef W25Q64_RMW_BUF_SIZE
#define W25Q64_RMW_BUF_SIZE         4096u
#endif


// 断电安全写开启标志，默认启动
#ifndef W25Q64_SAFE_JOURNAL_START
#define W25Q64_SAFE_JOURNAL_START    1
#endif

/* 断电安全写的日志区大小（字节）。
 * 日志区从芯片末尾倒推，默认 64KB，可容纳 15 个槽位；
 * 每 15 次安全写才需要擦除一次日志块，比单槽日志寿命长 15 倍。 */
#ifndef W25Q64_SAFE_JOURNAL_SIZE
#define W25Q64_SAFE_JOURNAL_SIZE    0x10000u
#endif

// 单次安全写最多保护的扇区大小，等于 W25Q64 的最小擦除粒度。 
#ifndef W25Q64_SAFE_SECTOR_SIZE
#define W25Q64_SAFE_SECTOR_SIZE     4096u
#endif


// 每条记录的标志，判断是否是一条有效记录
#ifndef W25Q64_WAL_MAGIC
#define W25Q64_WAL_MAGIC        0x57414C31u	
#endif

// 每条记录头（w25q64_wal_hdr_t）的大小 
#ifndef W25Q64_WAL_HDR_SIZE
#define W25Q64_WAL_HDR_SIZE     32u         
#endif

// 镜像从槽位的第 2 个页开始，保证页对齐
#ifndef W25Q64_WAL_PAYLOAD_OFF
#define W25Q64_WAL_PAYLOAD_OFF  256u         
#endif

 // 每个槽位 17 页：1 记录头 + 16 页镜像 
#ifndef W25Q64_WAL_SLOT_SIZE
#define W25Q64_WAL_SLOT_SIZE    4352u       
#endif

// 64KB / 4352 = 15 个槽位 
#ifndef W25Q64_WAL_SLOT_COUNT
#define W25Q64_WAL_SLOT_COUNT   15u         
#endif

#endif
