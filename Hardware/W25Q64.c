/*
 * 基于 SFUD 的可移植 W25Q64 服务层。
 *
 * 本文件不包含任何 MCU 相关代码，唯一的外部依赖是 SFUD 的 API（sfud.h），
 * 以及一个用于重试间隔的平台延时宏。
 */

#include "W25Q64.h"

//当前挂接的 Flash 设备，W25Q64_Init 成功前为 NULL。 
static const sfud_flash *s_flash;

/* IsErased() / Verify() 使用的小缓冲区。 */
static uint8_t s_io_buf[W25Q64_IO_CHUNK];

/* Update() 用来保留“部分扇区”数据的缓冲区。 */
static uint8_t s_rmw_buf[W25Q64_RMW_BUF_SIZE];

// 记录最新序号
static uint32_t s_wal_seq;

// 编译期检查头结构确实是 32 字节,确保偏移取值不会出现问题，后面是固定值偏移取值的。
typedef char w25q64_wal_hdr_size_check[(sizeof(w25q64_wal_hdr_t) == W25Q64_WAL_HDR_SIZE) ? 1 : -1];

#if (W25Q64_SAFE_JOURNAL_START != 0)
/* 编译期检查日志区配置是否合法：
 *   - 日志区大小必须按最小擦除粒度对齐，日志区擦除才不会越界擦到用户区；
 *   - 槽位要能放下记录头和 4KB 镜像；
 *   - 槽位表不能超出日志区，且至少要有 1 个槽位。 */
typedef char w25q64_cfg_journal_align_check[
    ((W25Q64_SAFE_JOURNAL_SIZE % W25Q64_SAFE_SECTOR_SIZE) == 0u) ? 1 : -1];
typedef char w25q64_cfg_slot_layout_check[
    ((W25Q64_WAL_PAYLOAD_OFF >= W25Q64_WAL_HDR_SIZE) &&
     (W25Q64_WAL_SLOT_SIZE >= (W25Q64_WAL_PAYLOAD_OFF + W25Q64_SAFE_SECTOR_SIZE))) ? 1 : -1];
typedef char w25q64_cfg_slot_fit_check[
    ((W25Q64_WAL_SLOT_SIZE != 0u) &&
     (W25Q64_WAL_SLOT_COUNT != 0u) &&
     (W25Q64_WAL_SLOT_COUNT <= (W25Q64_SAFE_JOURNAL_SIZE / W25Q64_WAL_SLOT_SIZE))) ? 1 : -1];
#endif


/* 内部具体实现 */

/**
  * 函    数：把 SFUD 的错误码转换成服务层错误码
  * 参    数：err SFUD的错误码
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t map_error(sfud_err err)
{
    switch (err) 
	{
		case SFUD_SUCCESS:
			return W25Q64_OK;
		case SFUD_ERR_NOT_FOUND:
			return W25Q64_ERR_NOT_FOUND;
		case SFUD_ERR_WRITE:
		case SFUD_ERR_READ:
			return W25Q64_ERR_IO;
		case SFUD_ERR_TIMEOUT:
			return W25Q64_ERR_TIMEOUT;
		case SFUD_ERR_ADDR_OUT_OF_BOUND:
			return W25Q64_ERR_RANGE;
		default:
			return W25Q64_ERR_IO;
    }
}


/**
  * 函    数：检查模块是否已经初始化
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t check_ready(void)
{
	// 检查s_flash是否有实例，sfud初始化是否成功
    if (s_flash == NULL) 
	{
        return W25Q64_ERR_NOT_INIT;
    }
    if (!s_flash->init_ok) 
	{
        return W25Q64_ERR_NOT_FOUND;
    }
	
    return W25Q64_OK;
}


/**
  * 函    数：越界检查，避免 addr + len 的 32 位加法回绕。
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：len == 0 视为合法的空操作。
  */
static w25q64_err_t check_range_chip(uint32_t addr, uint32_t len)
{
    uint32_t capacity;
	
	// 检查SFUD是否初始化成功
    w25q64_err_t err = check_ready();
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }
	
	// 地址大小不可以超过芯片容量大小
    capacity = s_flash->chip.capacity;
    if (addr >= capacity) 
	{
        return W25Q64_ERR_RANGE;
    }
	
	// 避免长度超过容量大小，不要用 addr+len > capacity, 避免 32 位加法回绕
    if (len > (capacity - addr)) 
	{
        return W25Q64_ERR_RANGE;
    }

    return W25Q64_OK;
}

/**
  * 函    数：用户可用区，对外“写/擦”接口用，排除末尾日志区。
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：len == 0 视为合法的空操作。
  */
static w25q64_err_t check_range_user(uint32_t addr, uint32_t len)
{
    w25q64_err_t err;
	uint32_t usable;
	
	// 物理越界检查
	err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
		return err;
	
#if (W25Q64_SAFE_JOURNAL_START != 0)
    {

		// 容量和日志区大小都必须按擦除粒度对齐，否则 SFUD 擦除取整时
		// 可能跨过用户区 / 日志区边界。
        if ((s_flash->chip.erase_gran == 0u) ||
            ((s_flash->chip.capacity % s_flash->chip.erase_gran) != 0u) ||
            ((W25Q64_SAFE_JOURNAL_SIZE % s_flash->chip.erase_gran) != 0u))
		{
            return W25Q64_ERR_JOURNAL;
        }

		// 用户可用区不可超过日志区
        usable = s_flash->chip.capacity - W25Q64_SAFE_JOURNAL_SIZE;
        if (addr >= usable) 
			return W25Q64_ERR_JOURNAL;
        if (len > (usable - addr)) 
			return W25Q64_ERR_JOURNAL;
    }
#endif
	
    return W25Q64_OK;
}



/**
  * 函    数：读一块数据，失败后按配置重试。
  * 参    数：addr 地址 buf 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t read_chunk(uint32_t addr, uint8_t *buf, uint32_t len)
{
    sfud_err err = SFUD_ERR_TIMEOUT;
    uint32_t attempt;

	// 失败重读机制,W25Q64_RETRY_TIMES重读次数，W25Q64_DELAY_MS重读间隔
    for (attempt = 0; attempt <= W25Q64_RETRY_TIMES; attempt++) 
	{
        // 调用SFUD读函数sfud_read
		err = sfud_read(s_flash, addr, (size_t)len, buf);
        if (err == SFUD_SUCCESS) 
		{
            return W25Q64_OK;
        }
		// 失败重试间隔
        if (attempt < W25Q64_RETRY_TIMES) 
		{
            W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS);
        }
    }
	
    return map_error(err);
}

/**
  * 函    数：按 W25Q64_IO_CHUNK 分块，连续读取任意长度。
  * 参    数：addr 地址 buf 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t read_raw(uint32_t addr, uint8_t *buf, uint32_t len)
{
	uint32_t chunk;
	
    while (len > 0) 
	{
		// 读取长度超过一块就只读一块
        chunk = (len > W25Q64_IO_CHUNK) ? W25Q64_IO_CHUNK : len;
		// 读数据
        w25q64_err_t err = read_chunk(addr, buf, chunk);
        if (err != W25Q64_OK) 
		{
            return err;
        }
		// 更新，为下一次读取做准备
        addr += chunk;
        buf += chunk;
        len -= chunk;
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：写一块数据，失败后按配置重试。
  * 参    数：addr 地址 buf 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：重复写同一段数据是可以的，但要覆盖数据请使用 W25Q64_EraseWrite() 函数
  */
static w25q64_err_t write_chunk(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    sfud_err err = SFUD_ERR_TIMEOUT;
    uint32_t attempt;

	// 失败重写机制,W25Q64_RETRY_TIMES重写次数，W25Q64_DELAY_MS重写间隔
    for (attempt = 0; attempt <= W25Q64_RETRY_TIMES; attempt++) 
	{
		// 调用SFUD写函数sfud_write
        err = sfud_write(s_flash, addr, (size_t)len, buf);
        if (err == SFUD_SUCCESS) 
		{
            return W25Q64_OK;
        }	
		// 失败重试间隔
        if (attempt < W25Q64_RETRY_TIMES) 
		{
            W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS);
        }
    }
	
    return map_error(err);
}


/**
  * 函    数：按 W25Q64_IO_CHUNK 分块，连续写入任意长度。
  * 参    数：addr 地址 buf 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：块边界可能落在页中间，SFUD 内部会再按 256 字节页切分。
  */
static w25q64_err_t write_raw(uint32_t addr, const uint8_t *buf, uint32_t len)
{
	uint32_t chunk;
	
    while (len > 0) 
	{
		// 写入长度超过一块就只写一块
        chunk = (len > W25Q64_IO_CHUNK) ? W25Q64_IO_CHUNK : len;
		
		// 写数据
        w25q64_err_t err = write_chunk(addr, buf, chunk);
        if (err != W25Q64_OK) 
		{
            return err;
        }
		
		// 更新，为下一次写做准备
        addr += chunk;
        buf += chunk;
        len -= chunk;
    }
	
    return W25Q64_OK;
}


/**
  * 函    数：擦除，失败后按配置重试。
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t erase_sectors(uint32_t addr, uint32_t len)
{
    sfud_err err = SFUD_ERR_TIMEOUT;
    uint32_t attempt;

	// 失败重读机制,W25Q64_RETRY_TIMES重擦次数，W25Q64_DELAY_MS重擦间隔
    for (attempt = 0; attempt <= W25Q64_RETRY_TIMES; attempt++) 
	{
		//调用SFUD擦除函数sfud_erase
        err = sfud_erase(s_flash, addr, (size_t)len);
        if (err == SFUD_SUCCESS) 
		{
            return W25Q64_OK;
        }
		// 失败重试间隔
        if (attempt < W25Q64_RETRY_TIMES) 
		{
            W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS);
        }
    }
	
    return map_error(err);
}



/**
  * 函    数：写日志区
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t chip_write_raw(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;
	
	err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
		return err;
	
    return write_raw(addr, data, len);
}

/**
  * 函    数：擦除日志区
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t chip_erase(uint32_t addr, uint32_t len)
{
    w25q64_err_t err;
	
	err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
		return err;
	
    return erase_sectors(addr, len);
}


/* 校验与查询*/

/**
  * 函    数：W25Q64_Verify在写完后读回校验。
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_Verify(uint32_t addr, const uint8_t *data, uint32_t len)
{
    const uint8_t *src = data;
    w25q64_err_t err;
    uint32_t done = 0;
	uint32_t remain;
	uint32_t chunk;
	uint32_t i;
	
	// 检查
    if ((src == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
    err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }

    while (done < len) 
	{
		// 计算一轮的数据长度
        remain = len - done;
        chunk = (remain > W25Q64_IO_CHUNK) ? W25Q64_IO_CHUNK : remain;
       
		// 读数据
		err = read_chunk(addr + done, s_io_buf, chunk);
        if (err != W25Q64_OK) 
		{
            return err;
        }
		// 比较
        for (i = 0; i < chunk; i++) 
		{
            if (s_io_buf[i] != src[done + i]) 
			{
                return W25Q64_ERR_VERIFY;
            }
        }
		
		// 更新
        done += chunk;
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：W25Q64_IsErased读回确认全 0xFF。
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_IsErased(uint32_t addr, uint32_t len)
{
    w25q64_err_t err;
    uint32_t done = 0;
	uint32_t remain;
	uint32_t chunk;
	uint32_t i;
	
	// 检查
    err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }

	
    while (done < len) 
	{
		// 计算一轮的数据长度
        remain = len - done;
        chunk = (remain > W25Q64_IO_CHUNK) ? W25Q64_IO_CHUNK : remain;

		// 读数据
        err = read_chunk(addr + done, s_io_buf, chunk);
        if (err != W25Q64_OK) 
		{
            return err;
        }
		// 比较
        for (i = 0; i < chunk; i++) 
		{
            if (s_io_buf[i] != 0xFFU) 
			{
                return W25Q64_ERR_NOT_ERASED;
            }
        }
		// 更新
        done += chunk;
    }

    return W25Q64_OK;
}

#if (W25Q64_VERIFY_AFTER_ERASE != 0)

/**
  * 函    数：把 [addr, addr+len) 向外取整到扇区边界，并限制在芯片容量内。
  * 参    数：addr 数据地址 len 数据长度 start 扇区开始 end 扇区结束
  * 返 回 值：w25q64_err_t
  * 注意：只用于擦除后的校验。
  */
static void rounded_erase_range(uint32_t addr, uint32_t len, uint32_t *start, uint32_t *end)
{
    uint32_t gran = s_flash->chip.erase_gran;

    *start = addr - (addr % gran);
    *end = addr + len;
    if ((*end % gran) != 0) 
	{
        *end += gran - (*end % gran);
    }
    if (*end > s_flash->chip.capacity) 
	{
        *end = s_flash->chip.capacity;
    }
	
}
#endif


/* 功能函数*/

/**
  * 函    数：W25Q64初始化
  * 参    数：index：sfud的设备表索引
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_InitEx(uint32_t index)
{
	//sfud初始化，sfud内部会将存储芯片的信息进行查询匹配
	sfud_err err = sfud_init();
    if (err != SFUD_SUCCESS) 
	{
        s_flash = NULL;
        return map_error(err);
    }

	//获取存储芯片的标识，s_flash中会存放芯片各项ID、重试、SPI设备等信息
    s_flash = sfud_get_device((size_t)index);
    if ((s_flash == NULL) || (!s_flash->init_ok)) 
	{
        s_flash = NULL;
        return W25Q64_ERR_NOT_FOUND;
    }

#if (W25Q64_SAFE_JOURNAL_START != 0)
    // 上电自动恢复：上次如果在日志提交后、写目标或置完成标记前掉电，在这里补完
    {
        w25q64_err_t recover_err = W25Q64_Recover();
        if (recover_err != W25Q64_OK) 
		{
            // s_flash不需要NULL，失败只是恢复失败，但连接的存储芯片仍能正常工作。
            return recover_err;
        }
    }
#endif
	
    return W25Q64_OK;
}

/**
  * 函    数：W25Q64初始化接口
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_Init(void)
{
	//现只有一个FLASH，之后可以在此添加多个FLASH。
    return W25Q64_InitEx(0);
}

/**
  * 函    数：W25Q64读取芯片信息
  * 参    数：info: w25q64的信息
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_GetInfo(w25q64_info_t *info)
{
	//检查是否初始化成功
    w25q64_err_t err = check_ready();
    if (err != W25Q64_OK) 
	{
        return err;
    }
	// 传入info非空
    if (info == NULL) 
	{
        return W25Q64_ERR_PARAM;
    }

    info->capacity = s_flash->chip.capacity;
    info->erase_size = s_flash->chip.erase_gran;
    info->page_size = (s_flash->chip.write_mode & SFUD_WM_PAGE_256B) ? 256 : 1;  //判断“是否支持 256 字节页编程”；支持就返回 256，否则返回 1 作为保守的字节粒度
    info->mf_id = s_flash->chip.mf_id;
    info->type_id = s_flash->chip.type_id;
    info->capacity_id = s_flash->chip.capacity_id;
	
	
    return W25Q64_OK;
}





/**
  * 函    数：W25Q64读取数据
  * 参    数：addr 地址 buf 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    w25q64_err_t err;

	// 参数检查
    if ((buf == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
	// 检查是否越界
    err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	
    if (len == 0) 
	{
        return W25Q64_OK;
    }
	
    return read_raw(addr, buf, len);
}

/**
  * 函    数：W25Q64快速写入数据
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_WriteRaw(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;

	// 参数检查
    if ((data == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
	// 检查是否越界
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }
	
    return write_raw(addr, data, len);
}

/**
  * 函    数：W25Q64写入数据
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：W25Q64_CHECK_BEFORE_WRITE：检查目标区已擦除。 W25Q64_VERIFY_AFTER_WRITE：在写完后读回校验
  */
w25q64_err_t W25Q64_Write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;

	// 参数检查
    if ((data == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
	// 检查是否越界
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }
	
	// 是否先检查目标区已擦除（全 0xFF）
#if (W25Q64_CHECK_BEFORE_WRITE != 0)
    {
      
        err = W25Q64_IsErased(addr, len);
        if (err != W25Q64_OK) 
		{
            return err;
        }

    }
#endif
	// 写数据
    err = write_raw(addr, data, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }

	// 在写完后读回校验
#if (W25Q64_VERIFY_AFTER_WRITE != 0)
    return W25Q64_Verify(addr, data, len);
#else
    return W25Q64_OK;
#endif
}

/**
  * 函    数：W25Q64擦写数据
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：W25Q64_VERIFY_AFTER_WRITE：在写完后读回校验
  */
w25q64_err_t W25Q64_EraseWrite(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;

	// 参数检查
    if ((data == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
	// 检查是否越界
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }

	// 在写之前擦除扇区
    err = W25Q64_Erase(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }

	// 写数据
    err = write_raw(addr, data, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }

	// 在写完后读回校验
#if (W25Q64_VERIFY_AFTER_WRITE != 0)
    return W25Q64_Verify(addr, data, len);
#else
    return W25Q64_OK;
#endif
}

/**
  * 函    数：W25Q64更新数据
  * 参    数：addr 地址 data 数据数组 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：
  */
w25q64_err_t W25Q64_Update(uint32_t addr, const uint8_t *data, uint32_t len)
{
    const uint8_t *src = data;
    uint32_t gran;
    uint32_t end;
    uint32_t sector;
    w25q64_err_t err;

	uint32_t copy_start;
	uint32_t copy_end;
	uint32_t src_off; 
	uint32_t sector_end;
	uint32_t sector_len;
	
	//判断是否符合条件
    if ((src == NULL) && (len != 0)) 
	{
        return W25Q64_ERR_PARAM;
    }
	// 检查是否越界
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }

    gran = s_flash->chip.erase_gran;
    if (gran == 0) 
	{
        return W25Q64_ERR_NOT_FOUND;
    }
    
    // 判断缓冲区是否大于芯片擦除粒度
    if (gran > W25Q64_RMW_BUF_SIZE)
    {
        return W25Q64_ERR_NO_MEM;
    }

   /* 快速路径：写入范围按最小擦除粒度（4KB）对齐，可以直接整段擦除再写。
	* 若长度和地址还满足 32KB/64KB 块对齐，SFUD 会根据 SFDP 擦除器表
	* 自动改用 0x52/0xD8 大块擦除命令；否则仍按 4KB 逐块擦。 */ 
    if (((addr % gran) == 0) && ((len % gran) == 0)) 
	{
        return W25Q64_EraseWrite(addr, data, len);
    }

    
   /* end: 是用户范围的结束地址，不包含
	* sector:从 addr 向下对齐到扇区边界开始，addr可能不是扇区开头 
	* addr:要写数据的地址
	* copy_start:本扇区里新数据第一个要改的字节
	* copy_end:本扇区里新数据最后一个要改的字节之后的位置 
	* src_off: 	用户数据缓冲区里的偏移 第一个不对齐的扇区：copy_start == addr，src_off = 0； 后面的扇区：src_off 就是“已经写过去多少字节”。
	* sector_end: 当前扇区的结束地址 后面判断“是不是整扇区都被覆盖”时会用到
	*/
	end = addr + len;
    for (sector = addr - (addr % gran); sector < end; sector += gran) 
	{
		// 计算覆盖数据的大小和偏移
		copy_start = (addr > sector) ? addr : sector;
        copy_end = (end < (sector + gran)) ? end : (sector + gran);
        src_off = copy_start - addr;
		// 当前扇区的结束地址
        sector_end = sector + gran;
		
        // 容量通常是擦除粒度的整数倍，这里仍做一次钳位，避免容量非整数倍时读到芯片范围之外。
		// sector_len 是扇区长度，正常等于 gran，只有“容量不是粒度整数倍”的芯片最后一块才会小于 gran
		sector_len = (sector_end <= s_flash->chip.capacity) ? gran : (s_flash->chip.capacity - sector);

		//刚好要写的新数据是整个扇区
        if ((copy_start == sector) && (copy_end == sector_end)) 
		{
            // 整个扇区都被新数据覆盖：直接擦除并写入。 
            err = W25Q64_Erase(sector, gran);
            if (err != W25Q64_OK) 
			{
                return err;
            }
            err = write_raw(sector, src + src_off, gran);
            if (err != W25Q64_OK) 
			{
                return err;
            }
        } 
		else //  部分扇区覆盖(读-改-擦-写)
		{
			// 先完整读出扇区，改掉请求覆盖的字节，再擦除并整体写回。
			err = read_raw(sector, s_rmw_buf, sector_len);
			if (err != W25Q64_OK) 
			{
				return err;
			}
			// 更新数据
			memcpy(&s_rmw_buf[copy_start - sector], src + src_off, copy_end - copy_start);
			
			// 擦除扇区  
			err = W25Q64_Erase(sector, sector_len);
			if (err != W25Q64_OK) 
			{
				return err;
			}
			
			// 整体写回
			err = write_raw(sector, s_rmw_buf, sector_len);
			if (err != W25Q64_OK) 
			{
				return err;
			}

        }
    }
	// 在写完后读回校验,校验的是用户请求的 [addr, addr+len)，不校验保留的邻居字节。
#if (W25Q64_VERIFY_AFTER_WRITE != 0)
    return W25Q64_Verify(addr, data, len);
#else
    return W25Q64_OK;
#endif
}

/**
  * 函    数：W25Q64擦除扇区
  * 参    数：addr 地址 len 数据长度
  * 返 回 值：w25q64_err_t
  * 注意：W25Q64_VERIFY_AFTER_ERASE：是否在擦完后读回确认全 0xFF。
  */
w25q64_err_t W25Q64_Erase(uint32_t addr, uint32_t len)
{
    w25q64_err_t err;

	// 检查是否越界
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0) 
	{
        return W25Q64_OK;
    }
	
	// 擦除函数
    err = erase_sectors(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }

	// 是否在擦完后读回确认全 0xFF,默认关
#if (W25Q64_VERIFY_AFTER_ERASE != 0)
    {
        uint32_t start;
        uint32_t end;
     
        rounded_erase_range(addr, len, &start, &end);
        err = W25Q64_IsErased(start, end - start);
        if (err != W25Q64_OK) 
		{
            return err;
        }
    }
#endif

    return W25Q64_OK;
}

/**
  * 函    数：W25Q64全擦
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_ChipErase(void)
{
    w25q64_err_t err = check_ready();

    if (err != W25Q64_OK) 
	{
        return err;
    }
    // 整片擦除可能几十秒
    return map_error(sfud_chip_erase(s_flash));
}


#if (W25Q64_SAFE_JOURNAL_START != 0)

/*  断电安全写（redo 日志）  */

/* 内部具体实现 */
/**
  * 函    数：CRC16-CCITT，初值 0xFFFF 
  * 参    数：crc 初始值 data 数据 len 数据长度
  * 返 回 值：w25q64_err_t
  */
static uint16_t wal_crc16(uint16_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i;

    while (len-- > 0u) 
	{
        crc ^= (uint16_t)((uint16_t)(*data++) << 8);
        for (i = 0u; i < 8u; i++) 
		{
            if ((crc & 0x8000u) != 0u) 
			{
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } 
			else 
			{
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

/**
  * 函    数：一条完整记录的 CRC：头的前 16 字节 + 镜像
  * 参    数：hdr 记录头 image 镜像数据
  * 返 回 值：w25q64_err_t
  */
static uint16_t wal_record_crc(const w25q64_wal_hdr_t *hdr, const uint8_t *image)
{
	//先算头的前 16 字节的CRC，在将CRC与镜像计算最终CRC
    uint16_t crc = wal_crc16(0xFFFFu, (const uint8_t *)hdr, 16u);

    return wal_crc16(crc, image, W25Q64_SAFE_SECTOR_SIZE);
}

/**
  * 函    数：日志区起始地址：从芯片容量末尾倒推 W25Q64_SAFE_JOURNAL_SIZE
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
static uint32_t wal_journal_addr(void)
{
    return s_flash->chip.capacity - W25Q64_SAFE_JOURNAL_SIZE;
}


/**
  * 函    数：第 index 个槽位的地址
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
static uint32_t wal_slot_addr(uint32_t index)
{
    return wal_journal_addr() + index * W25Q64_WAL_SLOT_SIZE;
}


/**
  * 函    数：安全写对芯片和 RAM 缓冲区的要求
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t wal_check_ready(void)
{
    w25q64_err_t err = check_ready();

    if (err != W25Q64_OK) 
	{
        return err;
    }
	// 存储芯片的总容量必须大于断电安全写的日志区大小
    if (s_flash->chip.capacity <= W25Q64_SAFE_JOURNAL_SIZE)
	{
        return W25Q64_ERR_NO_MEM;
    }
	// 存储芯片的最小擦除粒度要等于单次安全写最多保护的扇区大小
    if (s_flash->chip.erase_gran != W25Q64_SAFE_SECTOR_SIZE)
	{
        return W25Q64_ERR_NO_MEM;
    }	
	// 容量和日志区大小必须按擦除粒度对齐，保证日志区/用户区边界都落在扇区边界上
    if (((s_flash->chip.capacity % s_flash->chip.erase_gran) != 0u) ||
            ((W25Q64_SAFE_JOURNAL_SIZE % s_flash->chip.erase_gran) != 0u))
	{
        return W25Q64_ERR_NO_MEM;
    }
	//保存数据的缓冲区要大于等于单次安全写最多保护的扇区大小
    if (W25Q64_RMW_BUF_SIZE < W25Q64_SAFE_SECTOR_SIZE) 
	{
        return W25Q64_ERR_NO_MEM;
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：读 / 写一条记录头
  * 参    数：slot 槽位地址 hdr 记录头
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t wal_read_hdr(uint32_t slot, w25q64_wal_hdr_t *hdr)
{
	// sizeof 的操作数是类型, *hdr 的类型是 w25q64_wal_hdr_t
    return W25Q64_Read(slot, (uint8_t *)hdr, (uint32_t)sizeof(*hdr));
}

static w25q64_err_t wal_write_hdr(uint32_t slot, const w25q64_wal_hdr_t *hdr)
{
    return chip_write_raw(slot, (const uint8_t *)hdr, (uint32_t)sizeof(*hdr));
}

/**
  * 函    数：编程一个字节并读回确认，用于 commit/done 标记
  * 参    数：addr 地址 value 值
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t wal_program_byte(uint32_t addr, uint8_t value)
{
    w25q64_err_t err;
    uint8_t read_back = 0xFFu;

    err = chip_write_raw(addr, &value, 1u);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    err = W25Q64_Read(addr, &read_back, 1u);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	
    return (read_back == value) ? W25Q64_OK : W25Q64_ERR_VERIFY;
}

/**
  * 函    数：查找最后一个已提交的槽位，*latest 置 -1 表示没有
  * 参    数：latest 最后槽位
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t wal_find_latest(int32_t *latest)
{
    uint32_t i;
    w25q64_err_t err;
    w25q64_wal_hdr_t hdr;
	uint32_t latest_seq = 0;
	
    *latest = -1;
    for (i = 0u; i < W25Q64_WAL_SLOT_COUNT; i++) 
	{
		// 读记录头
        err = wal_read_hdr(wal_slot_addr(i), &hdr);
        if (err != W25Q64_OK) 
		{
            return err;
        }
		//检查记录头的magic和commit和是否是最新数据
        if ((hdr.magic == W25Q64_WAL_MAGIC) && (hdr.commit == 0x00u) 
            && ((*latest < 0) || (hdr.seq > latest_seq))) 
		{
			latest_seq = hdr.seq;
            *latest = (int32_t)i;
        }
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：查找第一个完整空白的槽位，*free_index 置 -1 表示全满。
  * 参    数：free_index  空白槽位索引
  * 返 回 值：w25q64_err_t
  * 注意：
  *	   -必须检查整个槽位（头 + 镜像）是否为 0xFF：
  *	   -日志块擦到一半掉电时，可能出现“头已擦干净、镜像还有残留”的槽，
  *     只查头会选中它，写入时按位与导致数据错误。
  */
static w25q64_err_t wal_find_free(int32_t *free_index)
{
    uint32_t i;
    w25q64_err_t err;

    *free_index = -1;
    for (i = 0u; i < W25Q64_WAL_SLOT_COUNT; i++) 
	{
        err = W25Q64_IsErased(wal_slot_addr(i), W25Q64_WAL_SLOT_SIZE);
        if (err == W25Q64_OK) 
		{
            *free_index = (int32_t)i;
            return W25Q64_OK;
        }
        if (err != W25Q64_ERR_NOT_ERASED) 
		{
            return err;     // 读失败，不能继续
        }
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：目标扇区必须对齐、在容量内，且不能和日志区重叠
  * 参    数：target 目标扇区
  * 返 回 值：w25q64_err_t
  */
static w25q64_err_t wal_check_target(uint32_t target)
{
	// 目标扇区必须对齐
    if ((target % W25Q64_SAFE_SECTOR_SIZE) != 0u) 
	{
        return W25Q64_ERR_RANGE;
    }
	// 在容量内
    if ((target + W25Q64_SAFE_SECTOR_SIZE) > s_flash->chip.capacity) 
	{
        return W25Q64_ERR_RANGE;
    }
	// 不能和日志区重叠
    if ((target + W25Q64_SAFE_SECTOR_SIZE) > wal_journal_addr()) 
	{
        return W25Q64_ERR_RANGE;
    }
	
    return W25Q64_OK;
}

/**
  * 函    数：上电恢复，扫描日志区并把未完成的新镜像重放到目标
  * 参    数：无
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_Recover(void)
{
    w25q64_err_t err;
    w25q64_wal_hdr_t hdr;
    int32_t latest;
    uint32_t slot;
    uint16_t crc;

	// 检查芯片和 RAM 缓冲区是否符合安全写条件
    err = wal_check_ready();
    if (err != W25Q64_OK) 
	{
        return err;
    }

	// 查找最后一个已提交的槽位
    err = wal_find_latest(&latest);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	// 没有记录，日志区全新
    if (latest < 0) 
	{
        return W25Q64_OK;
    }
	
	// 读取最新的记录头
    slot = wal_slot_addr((uint32_t)latest);
    err = wal_read_hdr(slot, &hdr);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	
	// 判断最新数据
	if (hdr.seq >= s_wal_seq) 
	{
		// 更新序号，用于遍历槽位时指出最新数据
		s_wal_seq = hdr.seq + 1u;
	}
	
	// 目标已经写完，不需要再校验日志内容，省掉一次 4KB 读 
    if (hdr.done == 0x00u) 
	{ 
        return W25Q64_OK;
    }
	
	//记录头出现问题
    if (hdr.length != W25Q64_SAFE_SECTOR_SIZE) 
	{
        return W25Q64_ERR_VERIFY;
    }

    // 把镜像读回 RAM，先校验日志本身是否完整 
    err = W25Q64_Read(slot + W25Q64_WAL_PAYLOAD_OFF, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	//校验CRC
    crc = wal_record_crc(&hdr, s_rmw_buf);
    if (crc != hdr.crc) 
	{
        // 日志损坏时绝不能用它去擦目标
        return W25Q64_ERR_VERIFY;
    }

	// 检查目标扇区是否符合擦写
    err = wal_check_target(hdr.target);
    if (err != W25Q64_OK) 
	{
        return err;
    }
	
	//擦写
	err =  W25Q64_EraseWrite(hdr.target, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE);
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 记录已提交，重放成功，置 done 防止下次上电重复重放
    return wal_program_byte(slot + 19u, 0x00u);
}

/**
  * 函    数：断电安全写，先写 redo 日志再擦写目标
  * 参    数：addr：目标地址，必须在同一个 4KB 扇区内 data：数据 len：长度，最大 4096
  * 返 回 值：w25q64_err_t
  */
w25q64_err_t W25Q64_SafeWrite(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;
    uint32_t sector;
    uint32_t offset;
    uint32_t slot;
    w25q64_wal_hdr_t hdr;
    int32_t free_index;

	w25q64_wal_hdr_t check_hdr;
	uint16_t check_crc;
	uint32_t check_pos = 0u;
	uint32_t chunk;
	
	// 检查是否符合断电安全写规范
    if ((data == NULL) && (len != 0u)) 
	{
        return W25Q64_ERR_PARAM;
    }
    err = check_range_user(addr, len);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (len == 0u) 
	{
        return W25Q64_OK;
    }
	// 检查芯片和 RAM 缓冲区是否符合安全写条件
    err = wal_check_ready();
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 单次安全写只保护一个扇区，且不能跨扇区
    offset = addr % W25Q64_SAFE_SECTOR_SIZE;
    if ((len > W25Q64_SAFE_SECTOR_SIZE) || (len > (W25Q64_SAFE_SECTOR_SIZE - offset))) 
	{
        return W25Q64_ERR_PARAM;
    }
	
	// 检查目标扇区是否符合擦写
    sector = addr - offset;
    err = wal_check_target(sector);
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 先处理上一次可能残留的未完成记录，避免把它的日志槽擦掉
    err = W25Q64_Recover();
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 构造目标扇区的最终镜像：没覆盖到的字节从旧数据里读出来
    if ((offset == 0u) && (len == W25Q64_SAFE_SECTOR_SIZE)) 
	{
        memcpy(s_rmw_buf, data, W25Q64_SAFE_SECTOR_SIZE);
    } 
	else 
	{
		//有旧数据读出
        err = W25Q64_Read(sector, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE);
        if (err != W25Q64_OK) 
		{
            return err;
        }
        memcpy(&s_rmw_buf[offset], data, len);
    }

    // 找一个空白槽位；全满就整块擦除日志区，从槽 0 重新开始
    err = wal_find_free(&free_index);
    if (err != W25Q64_OK) 
	{
        return err;
    }
    if (free_index < 0) 
	{
		// 全满
        err = chip_erase(wal_journal_addr(), W25Q64_SAFE_JOURNAL_SIZE);
        if (err != W25Q64_OK) 
		{
            return err;
        }
        free_index = 0;
    }
	// 空白槽位地址
    slot = wal_slot_addr((uint32_t)free_index);

    // 写记录头和镜像，commit/done 先保持 0xFF
    memset(&hdr, 0xFF, sizeof(hdr));
    hdr.magic = W25Q64_WAL_MAGIC;
    hdr.seq = s_wal_seq++;			//赋值并更新下一次序号
    hdr.target = sector;
    hdr.length = W25Q64_SAFE_SECTOR_SIZE;
    hdr.crc = wal_record_crc(&hdr, s_rmw_buf);

	// 填写记录头
    err = wal_write_hdr(slot, &hdr);
    if (err == W25Q64_OK) 
	{
		//写数据
        err = chip_write_raw(slot + W25Q64_WAL_PAYLOAD_OFF, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE);
    }
    if (err != W25Q64_OK) 
	{
        return err;     // 目标还没动，这个槽位作废即可
    }

    // 读回日志并重算 CRC，确认记录完整后才允许提交
	err = wal_read_hdr(slot, &check_hdr);
	if (err != W25Q64_OK) 
	{
		return err;
	}
	
	// 计算记录头CRC
	check_crc = wal_crc16(0xFFFFu, (const uint8_t *)&check_hdr, 16u);
	
	// 计算镜像数据CRC
	while (check_pos < W25Q64_SAFE_SECTOR_SIZE) 
	{
		chunk = W25Q64_SAFE_SECTOR_SIZE - check_pos;

		if (chunk > sizeof(s_io_buf)) 
		{
			chunk = (uint32_t)sizeof(s_io_buf);
		}
		err = W25Q64_Read(slot + W25Q64_WAL_PAYLOAD_OFF + check_pos, s_io_buf, chunk);
		if (err != W25Q64_OK) 
		{
			return err;
		}
		check_crc = wal_crc16(check_crc, s_io_buf, chunk);
		check_pos += chunk;
	}
	
	//判断CRC
	if ((check_hdr.magic != W25Q64_WAL_MAGIC) || (check_crc != hdr.crc)) 
	{
		return W25Q64_ERR_VERIFY;
	}

    // 提交点：commit 置 0 之后，即使目标还没写完，上电也能重放
    err = wal_program_byte(slot + 18u, 0x00u);
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 真正写数据，擦写目标扇区并校验
	err =  W25Q64_EraseWrite(sector, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE);
    if (err != W25Q64_OK) 
	{
        return err;
    }

    // 置 done，表示目标已经写完
    return wal_program_byte(slot + 19u, 0x00u);
}

#endif
