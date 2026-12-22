# 项目概述

STM32F103C8（Cortex-M3，64KB Flash / 20KB RAM）裸机工程，使用 STM32 标准外设库（SPL）+ 移植的 [SFUD](https://github.com/armink/SFUD) 通用 SPI Flash 驱动库读写 Winbond W25Q64（8MB）。

主函数`main`中调用 `Text_W25Q64()`；测试用例有覆盖参数边界、擦写读写、RMW 更新、跨页/跨扇区、Verify、pattern 和断电安全写，结果同时输出到 USART1（9600 8N1）和 0.96" OLED（PB8 SCL / PB9 SDA 软件 I2C）。

# 硬件连接
![连线图](images/STM32F103C8T6外设连线图.PNG)

| STM32 引脚 | 连接目标 | 功能 | 说明 |
|---|---|---|---|
| PA4 | W25Q64 引脚 1 (CS) | 片选 | 软件控制，`SPI_NSS_Soft` |
| PA5 | W25Q64 引脚 6 (CLK) | SPI1_SCK | 复用推挽输出 |
| PA6 | W25Q64 引脚 2 (DO / IO1) | SPI1_MISO | 上拉输入，Flash 输出 |
| PA7 | W25Q64 引脚 5 (DI / IO0) | SPI1_MOSI | 复用推挽输出 |
| PA9 | USB-TTL RXD | USART1_TX | 9600 8N1，调试信息输出 |
| PA10 | USB-TTL TXD | USART1_RX | 9600 8N1 |
| PB8 | OLED SCL | 软件 I2C 时钟 | GPIO 模拟 |
| PB9 | OLED SDA | 软件 I2C 数据 | GPIO 模拟 |
| 3.3V | W25Q64 引脚 8 (VCC)、OLED VCC | 电源 | 不可接 5V |
| GND | W25Q64 引脚 4 (GND)、OLED GND、USB-TTL GND | 地 | 共地 |
| 3.3V | W25Q64 引脚 3 (WP#)、引脚 7 (HOLD#) | 写保护 / 保持 | 不用四线模式时需上拉至 3.3V |

> 注：SPI 配置为模式 0（CPOL=0 / CPHA=1Edge）、MSB 先行、8bit、预分频 128（约 562.5kHz）。若 W25Q64 模块自带板载上拉，则 WP#/HOLD# 无需外部再拉高。

# 软件架构
| 层次 | 文件 | 职责 |
| --- | --- | --- |
| 应用/测试 | `User/main.c`、`User/Text_W25Q64.c` | 初始化外设并调用 `Text_W25Q64()` 运行全部测试用例 |
| 输出 | `Hardware/Serial.c`、`Hardware/OLED.c` | 测试结果输出到 USART1 与 OLED |
| 服务层 | `Hardware/W25Q64.c/.h`、`Hardware/W25Q64_Cfg.h` | 参数校验、分块重试、RMW 更新、Verify/IsErased、断电安全写 |
| 通用驱动 | `sfud/src/sfud.c`、`sfud_sfdp.c` | SFUD 核心：识别芯片、页/扇区对齐、写使能与忙等待 |
| 移植层 | `sfud/port/sfud_port.c`、`sfud/inc/sfud_cfg.h` | 把 SFUD 回调挂接到 SPI1，并配置设备表与功能开关 |
| 硬件层 | `Hardware/HardwareSPI.c`、`System/Delay.c` | SPI1 底层收发、软件片选 PA4、毫秒/微秒延时 |

# 快速使用
## SFUD配置
1. **配置`sfud_cfg.h`**
    - **SFUD_DEBUG_MODE:** 消息打印标志,需要看内部信息可开启(需要配置串口设置)
    - **SFUD_USING_SFDP:** 是否使用 SFDP 参数功能,SFUD会自动寻找支持SFDP的Flash信息
    - **SFUD_USING_FAST_READ:** 快速读模式
    - **SFUD_USING_FLASH_INFO_TABLE:** 是否使用该库自带的 Flash 参数信息表,不支持的Flash可以自行添加
    - **SFUD_XXXX_DEVICE_INDEX、SFUD_FLASH_DEVICE_TABLE：** Flash 设备表，存在多个 Flash时可以添加 Flash 设备表。
    - **SFUD_USING_QSPI:** 使用QSPI
    ```
    本项目使用方式，配置如下(可自行修改)：  
    #define SFUD_USING_SFDP
    #define SFUD_USING_FLASH_INFO_TABLE
    //Flash 设备表
    enum {
        SFUD_W25Q64_DEVICE_INDEX = 0,
    };
    #define SFUD_FLASH_DEVICE_TABLE               
    {                                               
        [SFUD_W25Q64_DEVICE_INDEX] = {.name = "W25Q64", .spi.name = "SPI1"},          
    }
    ```
    开启使用 SFDP 参数功能和使用该库自带的 Flash 参数信息表，并添加进设备表中。
2. **配置`sfud_port.c`**
    - 在**spi_write_read** 函数中配置自己的SPI通信接口
    - 在**sfud_spi_port_init**函数中配置自己的SPI接口初始化、禁止中断、重试机制。
    ```c
    本项目配置如下(可自行修改)：  
        static sfud_err spi_write_read(const sfud_spi *spi, const uint8_t *write_buf, size_t write_size, uint8_t *read_buf,
            size_t read_size) 
        {
            ...
            /**
            * add your spi write and read code
            */
            Hard_SPI_Start();	
            for(i = 0; i< write_size + read_size; i++)
            {
                uint8_t send = (i < write_size) ? write_buf[i] : SFUD_DUMMY_DATA;
                // Hard_SPI_SwapByte是自己设置的SPI通信接口，可换。
                if(!Hard_SPI_SwapByte(send, &recv))
                {
                    result = SFUD_ERR_TIMEOUT;
                    break;
                }
                if(i >= write_size)
                {
                    read_buf[i - write_size] = recv;
                }
            }   
            ...    
        }

        sfud_err sfud_spi_port_init(sfud_flash *flash) {
            sfud_err result = SFUD_ERR_NOT_FOUND;
            //要和stud_cfg.h中设置的一致，判断是否是你要设置的FLASH
            if(!strcmp(flash->spi.name, "SPI1"))
            {
                Hard_SPI_Init();
                flash->spi.wr = spi_write_read;
                flash->spi.lock = spi_lock;
                flash->spi.unlock = spi_unlock;
                flash->retry.delay = spi_delay;
                flash->retry.times = 60*10000;
                
                result = SFUD_SUCCESS;
            }
            
            
            return result;
        }
    ```

3. **在工程中初始化并获取控制句柄**
    - **sfud_init()** ：sfud初始化，sfud内部会遍历设备表将存储芯片的信息进行查询填写。
    - **s_flash = sfud_get_device((size_t)index)** ： 获取控制句柄，s_flash中会存放芯片各项ID、重试、SPI设备等信息， index是第一步配置的**SFUD_W25Q64_DEVICE_INDEX**的值
> 之后就可以用s_flash来使用sfud_read、sfud_erase、sfud_chip_erase、sfud_write、sfud_erase_write等函数控制读写W25Q64

> 注意：本项目使用的W25Q64支持使用SFUD，所以SFUD可以通过命令读取到参数信息。
## 本项目的使用
### 1. W25Q64 服务层的编译期配置
服务层可自由裁剪功能，可以根据自身使用情况决定是否开启该功能，具体含义如下：
- **W25Q64_IO_CHUNK：** 单次底层读 / 写事务的字节数，就是sfud_read和sfud_write读一次的大小，默认为256。
- **W25Q64_RETRY_TIMES：** 首次失败后的重试次数（0 表示只尝试一次），就是调用底层sfud的重复次数，默认2。
- **W25Q64_DELAY_MS：** 平台毫秒延时钩子，用于重试间隔。可自己配置延时函数。
- **W25Q64_RETRY_DELAY_MS：** 两次重试之间的延时（毫秒），需要**W25Q64_DELAY_MS** 有真实延时函数
- **W25Q64_CHECK_BEFORE_WRITE：** W25Q64_Write() 是否先检查目标区已擦除（全 0xFF），默认开启。
- **W25Q64_VERIFY_AFTER_WRITE：** W25Q64_Write() / EraseWrite() / Update() 是否在写完后读回校验，默认开启。
- **W25Q64_VERIFY_AFTER_ERASE：** W25Q64_Erase() 是否在擦完后读回确认全 0xFF，默认关闭。
- **W25Q64_RMW_BUF_SIZE：** W25Q64_Update() 用来保留部分扇区数据的缓冲区大小，默认4096。
- **W25Q64_SAFE_JOURNAL_START：** 断电安全写开启标志，默认启动。
- **W25Q64_SAFE_JOURNAL_SIZE：** 断电安全写的日志区大小（字节），默认 64KB（0x10000u）。
- **W25Q64_SAFE_SECTOR_SIZE：** 单次安全写最多保护的扇区大小，等于 W25Q64 的最小擦除粒度（4096u）。 
- **W25Q64_WAL_MAGIC：** 每条记录的标志，判断是否是一条有效记录，默认为0x57414C31。
- **W25Q64_WAL_HDR_SIZE：** 每条记录头（w25q64_wal_hdr_t）的大小 ，默认为32。
- **W25Q64_WAL_PAYLOAD_OFF：** 镜像从槽位的第 2 个页开始，保证页对齐，默认为256。
- **W25Q64_WAL_SLOT_SIZE：** 每个槽位 17 页：1 记录头 + 16 页镜像 ，默认为4352。
- **W25Q64_WAL_SLOT_COUNT：** 存放的日志数，64KB / 4352 = 15 个槽位。

### 2. API 说明
本项目中有一个错误码枚举(`w25q64_err_t`)和两个结构体（`w25q64_info_t、w25q64_wal_hdr_t`），用于错误码、Flash 的基本几何信息、安全写记录头，方便进行调试和查看状态。可通过**Text_W25Q64**来检查各API是否正常工作。
#### 2.1 初始化W25Q64
默认使用 0 号FLASH设备，即**SFUD_W25Q64_DEVICE_INDEX=0**指向的设备
```c
w25q64_err_t err = W25Q64_Init();
```
#### 2.2 指定初始化Flash设备
可以指定特定的Flash设备，**index**要和[配置sfud_cfg.h](#sfud配置)中的Flash设备表中指定的Flash设备索引**SFUD_XXXX_DEVICE_INDEX**一致。
```c
w25q64_err_t W25Q64_InitEx(uint32_t index);
```
#### 2.3 读取Flash信息
读取容量、擦除粒度、页大小和 JEDEC ID。
```c
w25q64_err_t W25Q64_GetInfo(w25q64_info_t *info);
```
#### 2.4 校验与查询
读取Flash设备的数据比较是否擦除或查询写入是否成功
```c
w25q64_err_t W25Q64_Verify(uint32_t addr, const uint8_t *data, uint32_t len);
w25q64_err_t W25Q64_IsErased(uint32_t addr, uint32_t len);
```
#### 2.5 读取函数
从 addr 读 len 字节。只要范围在芯片容量内，起始地址和长度都可以不对齐。
```c
w25q64_err_t W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len);
```
#### 2.6 写入函数
从 addr 写 len 字节，目标区必须已经擦除（全 0xFF），写入范围可以跨页、跨扇区，SFUD 内部会自动按页切分。
```c
w25q64_err_t W25Q64_Write(uint32_t addr, const uint8_t *data, uint32_t len);
```
#### 2.7 快速写函数
不检查“是否已擦除”、也不做读回校验的快速写入。适合调用者已经确认目标区为擦除态的大块连续写。仍然做越界检查和重试。
```c
w25q64_err_t W25Q64_WriteRaw(uint32_t addr, const uint8_t *data, uint32_t len);
```
#### 2.8 擦写函数
从 addr 写 len 字节，目标区会先擦除再写入。写入范围可以跨页、跨扇区，SFUD 内部会自动按页切分。**注意同一扇区里不属于 [addr, addr+len) 的数据会丢失**
```c
w25q64_err_t W25Q64_EraseWrite(uint32_t addr, const uint8_t *data, uint32_t len);
```
#### 2.9 部分修改函数
读-改-擦-写，保留受影响扇区中未被 [addr, addr+len) 覆盖的字节。**注意W25Q64_RMW_BUF_SIZE >= 擦除粒度**
```c
w25q64_err_t W25Q64_Update(uint32_t addr, const uint8_t *data, uint32_t len);
```
#### 2.10 擦除函数
擦除覆盖 [addr, addr+len) 的所有扇区。SFUD 会向外取整到扇区边界 
```c
w25q64_err_t W25Q64_Erase(uint32_t addr, uint32_t len);
```
#### 2.11 全擦函数
整片擦除（0xC7）。W25Q64 可能要几十秒。
```c
w25q64_err_t W25Q64_ChipErase();
```
#### 2.12 上电恢复函数
扫描芯片末尾的日志区，如果发现“已提交但没有写入目标”的记录，就把日志里的新扇区镜像重放到目标扇区。需要`W25Q64_SAFE_JOURNAL_START = 1`，开启后在`W25Q64_InitEx()` 会自动调用一次。
```c
w25q64_err_t W25Q64_Recover(void);
```
#### 2.13 安全写函数
把 [addr, addr+len) 写入目标扇区。addr 和 len 必须落在同一个 W25Q64_SAFE_SECTOR_SIZE（4KB）扇区内。会先将数据写入日志再写目标区，这样写目标区中途出现意外，下次上电由W25Q64_Recover()恢复。需要`W25Q64_SAFE_JOURNAL_START = 1`
```c
w25q64_err_t W25Q64_SafeWrite(uint32_t addr, const uint8_t *data, uint32_t len);
```
# 深入学习
## SFUD的内部机制
### 1. 解析sfud_init的实现
实现思路：通过循环遍历`flash_table`执行`sfud_device_init(&flash_table[i])`,给`flash_table`结构体赋值。
```c
for (i = 0; i < sizeof(flash_table) / sizeof(sfud_flash); i++) {
        flash_table[i].index = i;
        cur_flash_result = sfud_device_init(&flash_table[i]);
        if (cur_flash_result != SFUD_SUCCESS) {
            all_flash_result = cur_flash_result;
        }
    }
```
**flash_table**的结构体：
```c
typedef struct {
    char *name;             /**< 串行闪存名称 */
    size_t index;           /**< 闪存设备信息表的索引 @see flash_table */
    sfud_flash_chip chip;   /**< 闪存芯片信息 */
    sfud_spi spi;           /**< SPI 设备 */
    bool init_ok;           /**< 初始化成功标志 */
    bool addr_in_4_byte;    /**< 闪存使用4字节寻址 */
    struct {
        void (*delay)(void);    /**< 每次重试的延迟 */
        size_t times;           /**< 错误重试的默认次数 */
    } retry;
    void *user_data;        /**< 一些用户数据 */

    #ifdef SFUD_USING_QSPI
        sfud_qspi_read_cmd_format read_cmd_format;      /**< 快速读取命令格式 */
    #endif

    #ifdef SFUD_USING_SFDP
        sfud_sfdp sfdp;         /**< 通过JEDEC标准可发现的串行闪存参数 */
    #endif

} sfud_flash, *sfud_flash_t;

// 调用
static sfud_flash flash_table[] = SFUD_FLASH_DEVICE_TABLE;
```
- SFUD_FLASH_DEVICE_TABLE是在`sfud_cfg.h`中自己定义的Flash设备名称和SPI名称，除了这两项结构体其他的值由`sfud_device_init`来赋值。

### 2. 解析sfud_device_init的实现
实现思路：先执行硬件初始化`hardware_init`，在执行软件初始化`software_init`，初始化成功`flash->init_ok = true`
```c
result = hardware_init(flash);
if (result == SFUD_SUCCESS) {
    //软件初始化，用户可以自定义设置
    result = software_init(flash);
}
```
### 3. 解析hardware_init的实现
实现思路：
1. `sfud_spi_port_init`： 是移植层由用户实现的函数（声明为 extern），用于初始化 SPI 总线、引脚、时钟、设置 flash->spi.wr 读写回调等。这一步之后 `flash->spi.wr` 必须被赋值，否则后面会失败。
```c
result = sfud_spi_port_init(flash);
```
2. QSPI 默认读指令：启用 QSPI 支持时，默认读指令设为普通读 0x03（SFUD_CMD_READ_DATA）。后续可根据芯片能力改为 Fast Read / Dual / Quad Read。
```c
#ifdef SFUD_USING_QSPI
    /* set default read instruction */
    flash->read_cmd_format.instruction = SFUD_CMD_READ_DATA;
#endif /* SFUD_USING_QSPI */
```
3. 判断SPI 读写回调已初始化
```c
SFUD_ASSERT(flash->spi.wr);
```
4. 芯片参数不完整时自动探测读取 JEDEC ID：容量、写模式、擦除粒度、擦除命令任一为 0，说明用户没有静态填写芯片信息，需要运行时自动探测。
```c
if (flash->chip.capacity == 0 || flash->chip.write_mode == 0 || flash->chip.erase_gran == 0
        || flash->chip.erase_gran_cmd == 0) {
    /* read JEDEC ID include 制造商 ID, 存储器类型 ID and flash 容量 ID */
    result = read_jedec_id(flash);
    if (result != SFUD_SUCCESS) {
        return result;
    }
```
> 注意：如果在SFUD_FLASH_DEVICE_TABLE 中没有静态填写芯片信息，会读取 JEDEC ID，但读取失败会报错。SFUD_CMD_JEDEC_ID为0x9F，0x9F 是 SPI 兼容串行存储器（NOR/NAND Flash, MRAM, FRAM）读取 JEDEC ID 的“行业共识”指令。需要确定使用的存储设备是否符合标准。

5. 优先使用 SFDP 探测，`sfud_read_sfdp(flash)`读取成功时：
    - 名称置 NULL，要读取名称可以使用flash->name（name是用户在SFUD_FLASH_DEVICE_TABLE中设置的)
    ```c
    flash->chip.name = NULL;
    ```
    - 容量取 sfdp.capacity
    ```c
    flash->chip.capacity = flash->sfdp.capacity;
    ```
    - 写粒度：write_gran == 1 表示可按字节写 → SFUD_WM_BYTE；否则按 256 字节页写 → SFUD_WM_PAGE_256B。
    ```c
    if (flash->sfdp.write_gran == 1) {
        flash->chip.write_mode = SFUD_WM_BYTE;
    } else {
        flash->chip.write_mode = SFUD_WM_PAGE_256B;
    }
    ```
    - 擦除粒度：先取 eraser[0]，再遍历其余擦除类型，选择最小的有效擦除单位（代价是擦除速度慢，但兼容性最好、最灵活）。
    ```c
    flash->chip.erase_gran = flash->sfdp.eraser[0].size;
    flash->chip.erase_gran_cmd = flash->sfdp.eraser[0].cmd;
    for (i = 1; i < SFUD_SFDP_ERASE_TYPE_MAX_NUM; i++) {
        if (flash->sfdp.eraser[i].size != 0 && flash->chip.erase_gran > flash->sfdp.eraser[i].size) {
            flash->chip.erase_gran = flash->sfdp.eraser[i].size;
            flash->chip.erase_gran_cmd = flash->sfdp.eraser[i].cmd;
        }
    }
    ```

6. SFDP 失败，查静态参数表。遍历`flash_chip_table`，用 JEDEC ID 三项进行匹配，匹配成功后填充名称/容量/写模式/擦除粒度/擦除命令。
```c
for (i = 0; i < sizeof(flash_chip_table) / sizeof(sfud_flash_chip); i++) {
    if ((flash_chip_table[i].mf_id == flash->chip.mf_id)
            && (flash_chip_table[i].type_id == flash->chip.type_id)
            && (flash_chip_table[i].capacity_id == flash->chip.capacity_id)) {
        flash->chip.name = flash_chip_table[i].name;
        flash->chip.capacity = flash_chip_table[i].capacity;
        flash->chip.write_mode = flash_chip_table[i].write_mode;
        flash->chip.erase_gran = flash_chip_table[i].erase_gran;
        flash->chip.erase_gran_cmd = flash_chip_table[i].erase_gran_cmd;
        break;
    }
}
```
`flash_chip_table`中有支持的Flash设备，调用方式：
```c
    typedef struct {
        char *name; /**< 闪存芯片名称 */
        uint8_t mf_id; /**< 厂商ID */
        uint8_t type_id; /**< 存储类型ID */
        uint8_t capacity_id; /**< 容量ID */
        uint32_t capacity; /**< 闪存容量（字节） */
        uint16_t write_mode; /**< 写入模式 @see sfud_write_mode */
        uint32_t erase_gran; /**< 擦除粒度（字节） */
        uint8_t erase_gran_cmd; /**< 擦除粒度块命令 */
    } sfud_flash_chip;

    #define SFUD_FLASH_CHIP_TABLE                                                                                       \
    {                                                                                                                   \
        {"AT45DB161E", SFUD_MF_ID_ATMEL, 0x26, 0x00, 2L*1024L*1024L, SFUD_WM_BYTE|SFUD_WM_DUAL_BUFFER, 512, 0x81},      \
        ...
    }
    static const sfud_flash_chip flash_chip_table[] = SFUD_FLASH_CHIP_TABLE;
```

7. 校验探测结果并打印芯片信息
    - 探测后若仍有关键字段为 0，表示芯片不支持，可以在静态参数表添加参数信息。
    ```c
    if (flash->chip.capacity == 0 || flash->chip.write_mode == 0 || flash->chip.erase_gran == 0
            || flash->chip.erase_gran_cmd == 0) {
        SFUD_INFO("Warning: This flash device is not found or not supported.");
        return SFUD_ERR_NOT_FOUND;
    }
    ```
    - 查找制造商名并打印。
    ```c
    const char *flash_mf_name = NULL;
    /* find the manufacturer information */
    for (i = 0; i < sizeof(mf_table) / sizeof(sfud_mf); i++) {
        if (mf_table[i].id == flash->chip.mf_id) {
            flash_mf_name = mf_table[i].name;
            break;
        }
    }
    /* print manufacturer and flash chip name */
    if (flash_mf_name && flash->chip.name) {
        SFUD_INFO("Found a %s %s flash chip. Size is %ld bytes.", flash_mf_name, flash->chip.name,
                flash->chip.capacity);
    } else if (flash_mf_name) {
        SFUD_INFO("Found a %s flash chip. Size is %ld bytes.", flash_mf_name, flash->chip.capacity);
    } else {
        SFUD_INFO("Found a flash chip. Size is %ld bytes.", flash->chip.capacity);
    }
    ```
    三种情况：制造商名+芯片名都有 / 只有制造商名（SFDP 路径的典型情况）/ 都没有。  
    `SFUD_MF_TABLE`中有支持的制造商名，调用方式：
    ```c
    typedef struct {
    char *name;
    uint8_t id;
    } sfud_mf;

    #define SFUD_MF_TABLE                                     \
    {                                                         \
        {"Cypress",    SFUD_MF_ID_CYPRESS},                   \
        ...
    }

    static const sfud_mf mf_table[] = SFUD_MF_TABLE;
    ```

8. 复位 Flash：发送复位指令（0x66 Enable Reset + 0x99 Reset）。失败返回。
```c
result = reset(flash);
```

9. 解除写保护
    - AAI 模式芯片（常见于 SST/Microchip）:用 sfud_write_status(flash, true, 0x00) 清状态寄存器保护位（true 表示需要特定写使能流程）。
    ```c
    if (flash->chip.write_mode & SFUD_WM_AAI) {
        result = sfud_write_status(flash, true, 0x00);
    }
    ```
    - MX25L3206E：上电默认全保护，用 sfud_write_status(flash, false, 0x00) 解锁。
    ```c
    if ((0xC2 == flash->chip.mf_id) && (0x20 == flash->chip.type_id) && (0x16 == flash->chip.capacity_id)) {
            result = sfud_write_status(flash, false, 0x00);
    }
    ```
    - 其他芯片跳过

10. 4 字节地址模式切换：容量 > 16 MB（1 << 24 = 16,777,216 字节）→ 发送 0xB7 进入 4 字节地址模式，并设置 addr_in_4_byte = true。否则 addr_in_4_byte = false（3 字节地址）。后续读写/擦除会依据 addr_in_4_byte 决定地址字段长度。
```c
/* if the flash is large than 16MB (256Mb) then enter in 4-Byte addressing mode */
if (flash->chip.capacity > (1L << 24)) {
    result = set_4_byte_address_mode(flash, true);
} else {
    flash->addr_in_4_byte = false;
}
```
关键点: 
1. flash->chip.name = NULL：SFDP 路径下名称丢失，用 flash->name（用户在设备表中定义的别名）来标识。
2. SFDP 与静态表可共存：先 SFDP，失败后回退静态表；也可只启用其中之一。
3. 必须实现 sfud_spi_port_init 并设置 flash->spi.wr；若芯片无 SFDP，则需添加静态表或自己设置参数信息跳过探测分支。

> SFUD的初始化流程：sfud_init -> sfud_device_init -> hardware_init-> software_init（可选）

### 4. 解析sfud_get_device和sfud_get_device_num的实现
实现思路：`sfud_get_device_num`获取设备表中的设备数，返回`&flash_table[index]`。
```c
sfud_flash *sfud_get_device(size_t index) {
    if (index < sfud_get_device_num()) {
        return &flash_table[index];
    } else {
        return NULL;
    }
}

size_t sfud_get_device_num(void) {
    return sizeof(flash_table) / sizeof(sfud_flash);
}
```

### 5. 解析sfud_get_device_table的实现
实现思路：返回设备表`flash_table`，用于自己设置参数信息后可以通过`flash_table`来控制设备。
```c
const sfud_flash *sfud_get_device_table(void) {
    return flash_table;
}
```

### 6. 解析sfud_read的实现
实现思路：
1. 局部变量与判断：
    - **spi：** 指向 flash 关联的 SPI 抽象层（含 wr/qspi_read/lock/unlock 等回调）。
    - **cmd_data：** 发送命令缓冲。5 = 1 字节指令 + 最多 4 字节地址；再加 SFUD_READ_DUMMY_BYTE_CNT（Fast Read 的 dummy 字节数，通常为 1）。
    - **三个判断：** flash 非空、data 非空、init_ok 必须为真
```c
sfud_err result = SFUD_SUCCESS;
const sfud_spi *spi = &flash->spi;
uint8_t cmd_data[5 + SFUD_READ_DUMMY_BYTE_CNT];
uint8_t cmd_size;

SFUD_ASSERT(flash);
SFUD_ASSERT(data);
/* must be call this function after initialize OK */
SFUD_ASSERT(flash->init_ok);
```
2. 地址越界检查：防止读到芯片容量之外。
```c
if (addr + size > flash->chip.capacity) {
    SFUD_INFO("Error: Flash address is out of bound.");
    return SFUD_ERR_ADDR_OUT_OF_BOUND;
}
```
3. 锁定 SPI 总线：提供了 lock 回调（典型用于 RTOS 互斥量或关中断），则读操作全程持锁。这样"检查忙 → 发命令 → 收数据"的序列不会被其他任务打断，保证 SPI 事务的原子性。若回调为 NULL 则跳过（裸机单任务场景）。
```c
if (spi->lock) {
    spi->lock(spi);
}
```
4. 等待 Flash 空闲：读操作前轮询状态寄存器的 WIP/BUSY 位，直到芯片内部操作（写/擦）完成。失败则跳过发送，解锁并返回错误。在芯片忙时返回的数据不可靠。
```c
result = wait_busy(flash);
```
5. 发送读命令，QSPI专用路径：启用 `SFUD_USING_QSPI`，且 `read_cmd_format.instruction` 已被用户改为 Fast/Dual/Quad Read 等非 0x03 指令，则走 `spi->qspi_read`。
```c
#ifdef SFUD_USING_QSPI
        if (flash->read_cmd_format.instruction != SFUD_CMD_READ_DATA) {
            result = spi->qspi_read(spi, addr, (sfud_qspi_read_cmd_format *)&flash->read_cmd_format, data, size);
        } else
#endif
```
6. 发送读命令，通用 SPI 路径：
- 两种指令：`SFUD_USING_FAST_READ`和`普通Read`。
```c
#ifdef SFUD_USING_FAST_READ
            cmd_data[0] = SFUD_CMD_FAST_READ_DATA; //0x0B
#else
            cmd_data[0] = SFUD_CMD_READ_DATA;   //0x03
#endif
```
- 地址字节：按 flash->addr_in_4_byte 把 addr 填到 cmd_data[1..]，3 字节模式：cmd_data[1..3] = addr[23:0]，4 字节模式：cmd_data[1..4] = addr[31:0]。
```c
make_address_byte_array(flash, addr, &cmd_data[1]);
```
- 计算发送总长度：3 字节地址：1（cmd）+ 3（addr）= 4，4 字节地址：1（cmd）+ 4（addr）= 5

```c
cmd_size = flash->addr_in_4_byte ? 5 : 4;
```
-  追加 dummy 字节（仅 Fast Read）：Fast Read 要求命令 + 地址之后跟若干 dummy 字节（时钟空转，给芯片内部准备数据）。
```c
#ifdef SFUD_USING_FAST_READ
    // Only append dummy bytes if using fast read.
    for (uint8_t i = 0; i < SFUD_READ_DUMMY_BYTE_CNT; i++) {
        cmd_data[cmd_size] = SFUD_DUMMY_DATA;
        cmd_size++;
    }
#endif
```
- 读取数据：` spi->wr`是移植实现的核心回调,在`sfud_port.c`中实现。
```c
result = spi->wr(spi, cmd_data, cmd_size, data, size);
```
- 解锁并返回：
```c
if (spi->unlock) {
    spi->unlock(spi);
}
return result;
```
读取流程：
```

判断(flash/data/init_ok)
   ↓
地址越界? ──是──► 返回 ADDR_OUT_OF_BOUND（未加锁）
   ↓ 否
lock()
   ↓
wait_busy() ──失败──► unlock() → 返回错误
   ↓ 成功
┌─────────────────────────────────────┐
│ QSPI 且指令≠0x03 → qspi_read(...)   │
│ 否则:                               │
│   拼 cmd[0x03/0x0B] + addr(3/4B)    │
│   若 Fast Read 追加 dummy           │
│   spi->wr(cmd, data, size)          │
└─────────────────────────────────────┘
   ↓
unlock()
   ↓
返回 result
```

关键点: 
1. `wait_busy` 在读前做一次，保证芯片处于可响应读命令的状态；而写入/擦除后也需要它，说明这是通用的"等空闲"辅助函数。
2. `addr_in_4_byte` 与 `make_address_byte_array` 必须一致，二者都依赖该字段。`hardware_init` 中容量 > 16MB 时通过 `set_4_byte_address_mode` 设置它，形成闭环。
3. 越界检查在 `lock()` 之前，所以该错误路径不会触发 `unlock` —— 因为根本没锁。

### 7. 解析sfud_erase的实现
实现思路：
1. 局部变量与判断：
    - **cmd_data[5]：** 命令 + 最多 4 字节地址（与 sfud_read 不同，擦除命令不带 dummy 字节）
    - **cur_erase_cmd / cur_erase_size：** 本轮实际使用的擦除命令与粒度，每轮循环都可能变化（SFDP 会按需选择不同大小的擦除器）
    - **判断 init_ok：** 必须已完成初始化（否则 addr_in_4_byte、擦除命令等都不可信）
```c
sfud_err result = SFUD_SUCCESS;
const sfud_spi *spi = &flash->spi;
uint8_t cmd_data[5], cmd_size, cur_erase_cmd;
size_t cur_erase_size;

SFUD_ASSERT(flash);
/* must be call this function after initialize OK */
SFUD_ASSERT(flash->init_ok);
```
2. 地址越界检查：防止读到芯片容量之外。
```c
/* check the flash address bound */
if (addr + size > flash->chip.capacity) {
    SFUD_INFO("Error: Flash address is out of bound.");
    return SFUD_ERR_ADDR_OUT_OF_BOUND;
}
```
3. 整片擦除快捷路径：擦除正是整片区间，可以直接走 sfud_chip_erase（发送 Chip Erase 指令 0xC7）。
```c
if (addr == 0 && size == flash->chip.capacity) {
    return sfud_chip_erase(flash);
}
```
4. 锁定 SPI
```c
if (spi->lock) { 
    spi->lock(spi);
}
```
5. 循环擦除，每轮擦除命令与粒度可能不一样，分两条路径：
- SFDP 可用：调用 `sfud_sfdp_get_suitable_eraser(flash, addr, size)`，根据当前 addr 和剩余 size，在 SFDP 描述的多个擦除器（比如 4KB / 32KB / 64KB）中选出最合适的一个：
    - 起始地址对齐于某个粒度
    - 剩余长度能覆盖该粒度
    - 通常优先选较大的粒度以提升速度
    - 若都不满足，退回最小的那个
```c
#ifdef SFUD_USING_SFDP
    size_t eraser_index;
    if (flash->sfdp.available) {
        /* get the suitable eraser for erase process from SFDP parameter */
        eraser_index = sfud_sfdp_get_suitable_eraser(flash, addr, size);
        cur_erase_cmd = flash->sfdp.eraser[eraser_index].cmd;
        cur_erase_size = flash->sfdp.eraser[eraser_index].size;
    }
```
- SFDP 不可用：使用 `hardware_init` 阶段确定的静态擦除粒度（flash->chip.erase_gran / erase_gran_cmd，注意 hardware_init 中 SFDP 路径也是取"最小可用擦除器"作为静态粒度，这样能覆盖更多场景）。
```c
cur_erase_cmd = flash->chip.erase_gran_cmd;
cur_erase_size = flash->chip.erase_gran;
```
6. 写使能：发送 0x06（Write Enable），设置 WEL 位。擦除前必须先写使能，否则芯片会忽略擦除命令。这是 SPI NOR Flash 的通用要求，失败直接跳 __exit 清理。
```c
result = set_write_enabled(flash, true);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
7. 发送擦除命令 + 地址：只发不收（rx = NULL, rx_size = 0），响应通过后续轮询状态获得。
```c
cmd_data[0] = cur_erase_cmd;
make_address_byte_array(flash, addr, &cmd_data[1]);
cmd_size = flash->addr_in_4_byte ? 5 : 4;
result = spi->wr(spi, cmd_data, cmd_size, NULL, 0);
if (result != SFUD_SUCCESS) {
    SFUD_INFO("Error: Flash erase SPI communicate error.");
    goto __exit;
}
```
8. 等待擦除完成：轮询状态寄存器 0x05 的 WIP 位，失败直接跳 __exit 清理。
```c
result = wait_busy(flash);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
9. 推进地址与剩余长度：每次迭代开头已经执行了一次擦除（覆盖包含 addr 的那一整个 cur_erase_size 单元），本步只负责"扣掉已覆盖的字节数、推进 addr、判断是否结束"。
```c
/* make erase align and calculate next erase address */
if (addr % cur_erase_size != 0) {
    if (size > cur_erase_size - (addr % cur_erase_size)) {
        size -= cur_erase_size - (addr % cur_erase_size);
        addr += cur_erase_size - (addr % cur_erase_size);
    } else {
        goto __exit;
    }
} else {
    if (size > cur_erase_size) {
        size -= cur_erase_size;
        addr += cur_erase_size;
    } else {
        goto __exit;
    }
}
```
- addr 未对齐（addr % cur_erase_size != 0）：本轮擦除的是 `[addr - (addr % cur_erase_size), addr - (addr % cur_erase_size) + cur_erase_size)`，即包含 addr 的整个单元。 
- 这次擦除实际覆盖的"从 addr 开始算起"的有效范围是：`cur_erase_size - (addr % cur_erase_size)`。
- `size > cur_erase_size - (addr % cur_erase_size)`时`size -= 覆盖量`，`addr += 覆盖量`（对齐到下一个单元起点），继续循环。否则擦除完成直接`goto __exit`。
- addr 对齐：本轮擦除覆盖一个扇区大小，`size > cur_erase_size`扣掉一个单元，地址前进，继续。`size <= cur_erase_size`剩余已完全覆盖，`goto __exit`。
10. 结束：写禁止，解锁 SPI。
```c
__exit:
    /* set the flash write disable */
    set_write_enabled(flash, false);
    /* unlock SPI */
    if (spi->unlock) {
        spi->unlock(spi);
    }

    return result;
```
擦除流程：
```
判断(flash/init_ok)
   ↓
地址越界? ──是──► 返回 ADDR_OUT_OF_BOUND（未加锁）
   ↓ 否
整片擦除? ──是──► return sfud_chip_erase()（不经过 lock/unlock）
   ↓ 否
lock()
   ↓
while (size) {
    ├─ SFDP 选擦除器 / 静态粒度
    ├─ write_enable(true)   ──失败→ goto __exit
    ├─ 发 [cmd + addr]       ──失败→ goto __exit
    ├─ wait_busy            ──失败→ goto __exit
    └─ 推进 addr/size 或 goto __exit
}
   ↓
__exit: write_enable(false) → unlock() → return result
```
关键点：
1. 整片擦除特例优先：`addr==0 && size==capacity` 走 `Chip Erase`，避免很多次扇区擦。
2. SFDP 多擦除器动态选择：与 hardware_init 静态取最小粒度不同，运行时 `sfud_sfdp_get_suitable_eraser` 会在满足对齐和覆盖条件的前提下尽量选大粒度，显著提升大块擦除的性能。这是 SFUD 利用 SFDP 的核心价值之一。
3. 每轮重新选择擦除器：不是一次选定贯穿全程。因为随着 addr 推进和 size 减少，最优选择可能变化（例如开头未对齐只能用小扇区，对齐后可以切到大块）。
4. 未对齐处理：本函数不返回错、不报"未对齐"，而是把包含 addr 的整个擦除单元一并擦掉，然后从下一个单元边界继续。
5. wait_busy 的超时是性能/可靠性权衡点：大块擦除耗时可达数百毫秒，整片擦可达数十秒。移植层必须把超时设得足够长，否则会返回 SFUD_ERR_TIMEOUT。

### 8. 解析sfud_write的实现
实现思路：
1. SFUD 的统一写接口，本身只是一个模式分发器（dispatcher）：根据 `flash->chip.write_mode` 选择底层真正的实现函数。
2. SFUD_WM_PAGE_256B模式：
    - 发送 0x02（Page Program）命令 + 地址 + 最多 256 字节数据
    - 一次命令只能写一页，且数据不能跨页边界（否则会回绕到页首覆盖）
    - 内部由 page256_or_1_byte_write 负责：分页循环、跨页拆分、写使能、wait_busy、加锁解锁
```c
result = page256_or_1_byte_write(flash, addr, size, 256, data);
```
3. SFUD_WM_AAI模式：
    - 先发送 0xAD（AAI Word Program）进入 AAI 模式
    - 每发 2 字节数据，芯片内部地址自动 +2，无需重复发送地址
    - 写完后需发 0x04（Write Disable）退出 AAI
    - 优点：省去每页重复发送"命令 + 地址"的开销，连续写大块数据更快
    - 这就是 hardware_init 中 if (flash->chip.write_mode & SFUD_WM_AAI) sfud_write_status(flash, true, 0x00); 那段特殊处理的原因 —— AAI 模式芯片上电默认写保护，必须先解锁
```c
result = aai_write(flash, addr, size, data);
```
4. SFUD_WM_DUAL_BUFFER模式：未实现。

### 9. 解析page256_or_1_byte_write的实现
实现思路：
1. 局部变量与判断：
    - 5 + SFUD_WRITE_MAX_PAGE_SIZE：静态缓冲区，大小 = 5（1 字节命令 + 最多 4 字节地址）+ SFUD_WRITE_MAX_PAGE_SIZE（通常 256）。
    - write_gran 只允许 1 或 256：1 = 字节写模式（SFUD_WM_BYTE），256 = 页写模式（SFUD_WM_PAGE_256B）。
    - 判断 init_ok：依赖 addr_in_4_byte 等初始化字段
```c
sfud_err result = SFUD_SUCCESS;
const sfud_spi *spi = &flash->spi;
static uint8_t cmd_data[5 + SFUD_WRITE_MAX_PAGE_SIZE];
uint8_t cmd_size;
size_t data_size;

SFUD_ASSERT(flash);
/* only support 1 or 256 */
SFUD_ASSERT(write_gran == 1 || write_gran == 256);
/* must be call this function after initialize OK */
SFUD_ASSERT(flash->init_ok);
```
2. 地址越界检查：
```c
/* check the flash address bound */
if (addr + size > flash->chip.capacity) {
    SFUD_INFO("Error: Flash address is out of bound.");
    return SFUD_ERR_ADDR_OUT_OF_BOUND;
}
```
3. 锁定 SPI：
```c
/* lock SPI */
if (spi->lock) {
    spi->lock(spi);
}
```
4. 写使能：发送 0x06（Write Enable），置 WEL 位。每一次 Page Program 都要独立写使能 —— 因为上一轮 wait_busy 完成后芯片会自动清除 WEL（每次编程结束 WEL 复位），下一轮必须重新置位。
```c
result = set_write_enabled(flash, true);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
5. 拼接命令 + 地址：SFUD_CMD_PAGE_PROGRAM = 0x02，地址按 3/4 字节模式填充，cmd_size 为 4 或 5。
```c
cmd_data[0] = SFUD_CMD_PAGE_PROGRAM;
make_address_byte_array(flash, addr, &cmd_data[1]);
cmd_size = flash->addr_in_4_byte ? 5 : 4;
```
6. 计算本轮可写字节数（页对齐处理）：**核心约束是Page Program 不能跨页边界。**
    - addr 未对齐：`min(size, write_gran - (addr % write_gran))` —— 写到当前页末尾为止。
    - addr 已对齐：min(size, write_gran) —— 写整整一页或剩余全部。
```c
/* make write align and calculate next write address */
if (addr % write_gran != 0) {
    if (size > write_gran - (addr % write_gran)) {
        data_size = write_gran - (addr % write_gran);
    } else {
        data_size = size;
    }
} else {
    if (size > write_gran) {
        data_size = write_gran;
    } else {
        data_size = size;
    }
}
```
7. 更新size和addr：
```c
size -= data_size;
addr += data_size;
```
8. 发送并等待完成：
    - 拷贝数据到缓冲区，总长度 = cmd_size + data_size，最大 5 + 256 = 261。
    - spi->wr(spi, cmd_data, cmd_size + data_size, NULL, 0)：把命令+地址+数据一次性送出去
    - wait_busy：轮询状态寄存器 0x05 的 WIP 位，等待本次 Page Program 真正把数据编入存储单元。
```c
memcpy(&cmd_data[cmd_size], data, data_size);

result = spi->wr(spi, cmd_data, cmd_size + data_size, NULL, 0);
if (result != SFUD_SUCCESS) {
    SFUD_INFO("Error: Flash write SPI communicate error.");
    goto __exit;
}
result = wait_busy(flash);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
9. 更新data:
    - 在这里更新是因为拷贝数据到缓冲区时需要原始 data 拷贝本段。
```c
data += data_size;
```
10. 结束：写禁止，解锁 SPI。
```c
__exit:
    /* set the flash write disable */
    set_write_enabled(flash, false);
    /* unlock SPI */
    if (spi->unlock) {
        spi->unlock(spi);
    }
```
写入流程：
```
判断(flash / write_gran∈{1,256} / init_ok)
   ↓
地址越界? ──是──► 返回 ADDR_OUT_OF_BOUND（未加锁）
   ↓ 否
lock()
   ↓
while (size) {
    ├─ set_write_enabled(true)            ──失败→ goto __exit
    ├─ cmd_data[0]=0x02 + 地址(3/4B)       （拼命令前缀）
    ├─ data_size = min(size, 到页尾剩余)    （页对齐，防回绕）
    ├─ size -= data_size; addr += data_size
    ├─ memcpy(cmd_data+cmd_size, data, data_size)
    ├─ spi->wr(cmd_data, cmd_size+data_size, NULL, 0) ──失败→ goto __exit
    ├─ wait_busy                          ──失败→ goto __exit
    └─ data += data_size
}
   ↓
__exit: set_write_enabled(false) → unlock() → return result
```
关键点：
1. 页边界保护是核心：Page Program 跨页会回绕覆盖，代码通过 data_size 计算确保 addr + data_size 永不越过页边界。
2. 每页一次写使能：WEL 在每次编程完成后自动清零，所以循环体内每轮都要 set_write_enabled(true)。

### 10. 解析aai_write的实现
实现思路：
1. 局部变量与判断：
    - cmd_data[8]：比 page256_or_1_byte_write 小得多，因为 AAI 每次只发"命令 + 地址 + 2 字节"或"命令 + 2 字节"，最坏情况 4 字节地址：1 + 4 + 2 = 7 字节，8 字节够用。
    - first_write：标志首次写入（需要带地址）与后续写入（地址自动递增，只需发数据）。
    - 判断 init_ok：依赖 addr_in_4_byte。
```c
sfud_err result = SFUD_SUCCESS;
const sfud_spi *spi = &flash->spi;
uint8_t cmd_data[8], cmd_size;
bool first_write = true;

SFUD_ASSERT(flash);
SFUD_ASSERT(flash->init_ok);
```
2. 地址越界检查：
```c
/* check the flash address bound */
if (addr + size > flash->chip.capacity) {
    SFUD_INFO("Error: Flash address is out of bound.");
    return SFUD_ERR_ADDR_OUT_OF_BOUND;
}
```
3. 锁定 SPI：
```c
/* lock SPI */
if (spi->lock) {
    spi->lock(spi);
}
```
4. 奇数地址预处理：**AAI Word Program 要求目标地址必须偶对齐**（每次编程一个 word = 2 字节，地址自动 +2）。若起始 addr 为奇数，先用通用字节写把 1 字节写掉，使地址对齐到偶数。
    - addr++、data++、size-- 三个游标同步前移
    - 调用 page256_or_1_byte_write(flash, addr, 1, 1, data)，write_gran = 1（字节写）
```c
if (addr % 2 != 0) {
    result = page256_or_1_byte_write(flash, addr++, 1, 1, data++);
    if (result != SFUD_SUCCESS) {
        goto __exit;
    }
    size--;
}
```
> 注意：page256_or_1_byte_write 内部会再次调用 spi->lock(spi) —— 而外层 aai_write 已经加过锁了。若移植层的 lock 是非递归互斥量（例如普通 FreeRTOS mutex），会自死锁。这是 SFUD 源码中已知的设计瑕疵，通常靠以下方式规避：移植层用递归 mutex 移植层用关中断作为"锁" lock 置 NULL（裸机单任务场景）
5. 循环写前处理：
    - 进入 AAI 模式前写使能一次（0x06）。AAI 的特性是：进入模式后每次 word program 完成后 WEL 会被自动重新置位，所以不需要在循环体内每轮重新写使能。
    - SFUD_CMD_AAI_WORD_PROGRAM = 0xAD
    - 循环条件 size >= 2：AAI 一次写 2 字节，不足 2 字节时退出循环，尾部单独处理
```c
/* set the flash write enable */
result = set_write_enabled(flash, true);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
/* loop write operate. */
cmd_data[0] = SFUD_CMD_AAI_WORD_PROGRAM;
while (size >= 2) {
```
6. 首次写入：命令 + 地址 + 2 字节数据：
```c
if (first_write) {
    make_address_byte_array(flash, addr, &cmd_data[1]);
    cmd_size = flash->addr_in_4_byte ? 5 : 4;
    cmd_data[cmd_size] = *data;
    cmd_data[cmd_size + 1] = *(data + 1);
    first_write = false;
}
```
7. 后续写入：命令 + 2 字节数据（无地址）：
```c
else {
    cmd_size = 1;
    cmd_data[1] = *data;
    cmd_data[2] = *(data + 1);
}
```
8. 发送并等待：
    - spi->wr(spi, cmd_data, cmd_size + 2, NULL, 0)，前缀加两字节数据cmd_size + 2。
    - wait_busy：轮询状态寄存器 0x05 的 WIP 位，等待本次 Page Program 真正把数据编入存储单元。 
```c
result = spi->wr(spi, cmd_data, cmd_size + 2, NULL, 0);
if (result != SFUD_SUCCESS) {
    SFUD_INFO("Error: Flash write SPI communicate error.");
    goto __exit;
}

result = wait_busy(flash);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
9. 更新：每次前进一个 word（2 字节），与芯片内部的自动递增保持同步。
```c
size -= 2;
addr += 2;
data += 2;
```
10. 退出 AAI 模式：AAI 模式只能通过 0x04（Write Disable / WRDI）退出。如果循环正常结束（size < 2）而没有退出 AAI，后续再对该器件发任何命令都可能被解释为 AAI 数据字节，导致芯片行为异常。所以这里必须发 0x04。
```c
/* set the flash write disable for exit AAI mode */
result = set_write_enabled(flash, false);
```
11. 尾部 1 字节处理：循环结束后若还剩 1 字节（原始 size 为奇数，或经过奇数地址预处理后仍为奇数），用通用字节写处理。
    - 必须 `result == SFUD_SUCCESS` 才执行 —— 如果前面的 set_write_enabled(false) 失败（比如 SPI 通信异常），跳过尾部写，避免在状态不明的芯片上继续操作。
```c
/* write last one byte data when origin write size is odd */
if (result == SFUD_SUCCESS && size == 1) {
    result = page256_or_1_byte_write(flash, addr, 1, 1, data);
}
```
12. 结束：写禁止，解锁 SPI。
    - 正常完成路径：第 6 步已经发过 0x04 退出 AAI，这里不再重复
    - 异常路径（在循环中或写使能失败跳过来）：可能仍处于 AAI 模式或 WEL 仍置位，这里补发 0x04 确保退出 AAI 模式、清 WEL —— 防止芯片留在 AAI 模式影响后续操作
```c
__exit:
    if (result != SFUD_SUCCESS) {
        set_write_enabled(flash, false);
    }
    /* unlock SPI */
    if (spi->unlock) {
        spi->unlock(spi);
    }
```
> 注意：即使 set_write_enabled(false) 本身失败，返回值也不覆盖 result，保留原始错误码供诊断。

写入流程：
```
判断(flash / init_ok)
   ↓
地址越界? ──是──► 返回 ADDR_OUT_OF_BOUND（未加锁）
   ↓ 否
lock()
   ↓
addr 奇数? ──是──► page256_or_1_byte_write(addr, 1, gran=1, data)
   │                     └─内部再次 lock，可能死锁
   │                 失败→ goto __exit
   │                 addr++, data++, size--
   ↓
set_write_enabled(true)   ──失败→ goto __exit
   ↓
cmd_data[0] = 0xAD
while (size >= 2):
    ├─ first_write? 带地址 : 只发 0xAD + 2 字节
    ├─ spi->wr(cmd_data, ...)         ──失败→ goto __exit
    ├─ wait_busy                      ──失败→ goto __exit
    └─ size -= 2; addr += 2; data += 2
   ↓
set_write_enabled(false)  ← 退出 AAI 模式（必须）
   ↓
result==SUCCESS && size==1?
    └─ page256_or_1_byte_write(addr, 1, gran=1, data)
                            └─内部再次 lock，可能死锁
   ↓
__exit:
    result!=SUCCESS? → set_write_enabled(false)  ← 异常时补发退出 AAI
    unlock()
    return result
```
关键点：
1. AAI 的"快"：page256_or_1_byte_write 每页都要"写使能 + 发命令+地址+数据 + 等待"，AAI 模式进入后只需一次写使能，每次只发 0xAD + 2 字节（地址自动递增），省去重复的地址传输。
2. AAI 必须偶地址：这是 AAI Word Program 硬件约束，代码通过"奇数地址先写 1 字节"优雅处理，使主循环始终从偶地址开始。
3. 必须发 0x04 退出 AAI 模式：不发芯片会停留在 AAI 模式，后续命令被误解析。

### 11. 解析sfud_erase_write的实现
实现思路：调用 `sfud_erase`擦除目标区间，仅当擦除成功时才调用 `sfud_write`写入。
```c
sfud_err result = SFUD_SUCCESS;

result = sfud_erase(flash, addr, size);

if (result == SFUD_SUCCESS) {
    result = sfud_write(flash, addr, size, data);
}
```
### 12. 解析sfud_chip_erase的实现
实现思路：
1. 局部变量与判断：
    - cmd_data[4]：普通 Flash 的整片擦除命令只有 1 字节（0xC7 或 0x60），但 AT45 系列双缓冲 Flash 需要 4 字节序列（0xC7 0x94 0x80 0x9A），所以缓冲区开到 4 字节。
    - 判断 init_ok：整片擦除前必须已完成初始化。
```c
sfud_err result = SFUD_SUCCESS;
const sfud_spi *spi = &flash->spi;
uint8_t cmd_data[4];

SFUD_ASSERT(flash);
/* must be call this function after initialize OK */
SFUD_ASSERT(flash->init_ok);
```
2. 锁定 SPI：
```c
/* lock SPI */
if (spi->lock) {
    spi->lock(spi);
}
```
3. 写使能：
```c
/* set the flash write enable */
result = set_write_enabled(flash, true);
if (result != SFUD_SUCCESS) {
    goto __exit;
}
```
4. 发送整片擦除命令（分两种）：

    - AT45 系列双缓冲 (4 字节特殊序列)： 4 字节序列是 C7 94 80 9A。
    - 普通 Flash(单字节命令)：SFUD_CMD_ERASE_CHIP是 C7。
    ```c
        cmd_data[0] = SFUD_CMD_ERASE_CHIP;
    /* dual-buffer write, like AT45DB series flash chip erase operate is different for other flash */
    if (flash->chip.write_mode & SFUD_WM_DUAL_BUFFER) {
        cmd_data[1] = 0x94;
        cmd_data[2] = 0x80;
        cmd_data[3] = 0x9A;
        result = spi->wr(spi, cmd_data, 4, NULL, 0);
    } else {
        result = spi->wr(spi, cmd_data, 1, NULL, 0);
    }
    ```
5. 发送失败处理：
```c
if (result != SFUD_SUCCESS) {
    SFUD_INFO("Error: Flash chip erase SPI communicate error.");
    goto __exit;
}
```
6. 等待擦除完成：
```c
result = wait_busy(flash);
```
7. 结束：写禁止，解锁 SPI。
```c
__exit:
    /* set the flash write disable */
    set_write_enabled(flash, false);
    /* unlock SPI */
    if (spi->unlock) {
        spi->unlock(spi);
    }
```
全片擦除流程：
```
断言(flash / init_ok)
   ↓
lock()
   ↓
set_write_enabled(true)  ──失败→ goto __exit
   ↓
┌────────────────────────────────────────┐
│ write_mode & DUAL_BUFFER?              │
│   是 → 发 [0xC7, 0x94, 0x80, 0x9A] (4B)│
│   否 → 发 [0xC7] (1B)                  │
└────────────────────────────────────────┘
   ↓ SPI 失败 → goto __exit
wait_busy()              ──失败→ goto __exit
   ↓
__exit: set_write_enabled(false) → unlock() → return result
```

## 项目的具体实现
### 1. 了解W25Q64
![W25Q64](images/W25Q64.PNG)  
W25Qxx系列是一种低成本、小型化、使用简单的非易失性存储器，常应用于数据存储、字库存储、固件程序存储等场景  
存储介质：Nor Flash（闪存）  
时钟频率（W25Q64BV版本）：80MHz / 160MHz (Dual SPI) / 320MHz (Quad SPI) 

#### 1.1 存储容量：   
| 名称 | 容量 |
| --- | --- |
| W25Q40  | 4Mbit / 512KByte |
| W25Q80  | 8Mbit / 1MByte   |
| W25Q16  | 16Mbit / 2MByte  |
| W25Q32  | 32Mbit / 4MByte  |
| W25Q64  | 64Mbit / 8MByte  |
| W25Q128 | 128Mbit / 16MByte |
| W25Q256 | 256Mbit / 32MByte |
#### 1.2 引脚功能：
| 引脚      |功能 |
| ---   | --- |
| VCC、GND	|电源（2.7~3.6V）|
| CS（SS）	|SPI片选|
| CLK（SCK）|SPI时钟|
| DI（MOSI）|SPI主机输出从机输入|
| DO（MISO）|SPI主机输入从机输出|
| WP	    |写保护|
| HOLD	    |数据保持|
#### 1.3 操作事项：
写入操作时：
- 写入操作前，必须先进行写使能
- 每个数据位只能由1改写为0，不能由0改写为1
- 写入数据前必须先擦除，擦除后，所有数据位变为1
- 擦除必须按最小擦除单元进行
- 连续写入多字节时，最多写入一页的数据，超过页尾位置的数据，会回到页首覆盖写入
- 写入操作结束后，芯片进入忙状态，不响应新的读写操作

读取操作时：
- 直接调用读取时序，无需使能，无需额外操作，没有页的限制，读取操作结束后不会进入忙状态，但不能在忙状态时读取

#### 1.4 W25Q64容量分布：
![W25Q64内存分布图](images/W25Q64内存分布图.PNG) 
- 总大小为8MB 
- 总共有128块(64KB)，每块有16个扇区（4KB），每个扇区有16页(256Byte)。
- 最小的擦拭大小是一个扇区，而不是一页。
- 页地址和字节地址锁存/计数器，用来指定地址的。SPI发来三个字节地址，因为一页256字节，所以一页内的地址取决最低一个字节，高位的两个字节对应页地址
- 256RAM缓存区用于读写，写入数据先在缓存区再写入Flash中，数据从缓存区到Flash需要时间，所以有忙等待时间。
- 要这个缓存区是因为Flash要数据掉电不丢失需要时间，所以先用缓存区先存着。
#### 1.5 状态寄存器
![状态寄存器](images/状态寄存器.PNG) 
- **BUSY：** 忙等待位，在Flash设备忙时是无法读写数据的，BUSY = 1。BUSY = 0就是设备可以进行下一步操作了。
- **WEL：** 写使能锁存位，写使能WEL会置一代表可以写入操作，写失能时WEL会置零代表无法写入。每次写数据前要写使能，而写函数内部会自动调用写失能。
#### 1.6 厂商ID
![芯片ID](images/芯片ID.PNG) 
#### 1.7 指令集
![指令集](images/指令集.PNG) 
- 在项目的`W25Q64_Ins.h`中包含了W25Q64的各种指令，仅作指令速查参考。

> W25Q64上述的这些细节实现在SFUD中已经实现,实际使用只需要知道容量的分布即可.具体实现见[SFUD的内部机制](#sfud的内部机制)

### 2. 代码架构
`W25Q64.c`是位于 SFUD 通用驱动之上的**可移植服务层**，本身不直接操作寄存器，只负责参数校验、分块与重试、数据语义处理以及错误码统一，底层操作全部交给 `sfud_*` / `sfud_port.c`。

```
┌─────────────────────────────────────────────────────────────────┐
│  公开 API（W25Q64.h）                                            │
│                                                                 │
│  初始化/查询        读写                   擦除                   │
│  W25Q64_InitEx ─┐   W25Q64_Read           W25Q64_Erase          │
│  W25Q64_Init    │   W25Q64_Write          W25Q64_ChipErase      │
│  W25Q64_GetInfo │   W25Q64_WriteRaw                             │
│                 │   W25Q64_EraseWrite                           │
│                 │   W25Q64_Update (RMW)                         │
│  校验           │  断电安全写（WAL）                              │
│  W25Q64_Verify  │   W25Q64_Recover      W25Q64_SafeWrite        │
│  W25Q64_IsErased│                                               │
└─────────┬───────┴───────────────┬───────────────────────────────┘
          │                       │
          ▼                       ▼
┌──────────────────┐   ┌─────────────────────────────────────────┐
│  校验/状态层      │   │  安全写子系统 (W25Q64_SAFE_JOURNAL_START)│
│  check_ready     │   │  wal_check_ready / wal_check_target     │
│  check_range_chip│   │  wal_crc16 / wal_record_crc             │
│  check_range_user│   │  wal_journal_addr / wal_slot_addr       │
│  map_error       │   │  wal_read_hdr / wal_write_hdr           │
│  rounded_erase   │   │  wal_program_byte                       │
│                  │   │  wal_find_latest / wal_find_free        │
└─────────┬────────┘   └────────────────┬────────────────────────┘
          │                             │ 内部复用 Read/EraseWrite
          ▼                             ▼ / chip_write_raw / chip_erase
┌─────────────────────────────────────────────────────────────────┐
│  传输层（分块 + 重试）                                            │
│  read_chunk  ──► read_raw      (每块失败重试 W25Q64_RETRY_TIMES) │
│  write_chunk ──► write_raw                                      │
│  erase_sectors (整段擦除，失败重试)                               │
│  chip_write_raw / chip_erase (仅内部用，允许访问日志区)           │
└─────────────────────────────┬───────────────────────────────────┘
                              ▼
                    SFUD API: sfud_init / sfud_get_device /
                    sfud_read / sfud_write / sfud_erase /
                    sfud_chip_erase
                              ▼
                    sfud_port.c → Hard_SPI (SPI1)
```
### 2.1 静态状态与编译期约束
- **s_flash:** 指向 SFUD 设备表的 Flash 设备指针；该指针在初始化完成前为 NULL。现阶段是一个指针类型只能指向一个设备,如果需要同时多个Flash设备可改为指针数组。

- **s_io_buf[W25Q64_IO_CHUNK]：** IsErased() / Verify() 使用的小缓冲区，也用作安全写校验时的分块缓冲区。W25Q64_IO_CHUNK的大小最小不要小于一页大小，而值越大占工程的RAM越大。

- **s_rmw_buf[W25Q64_RMW_BUF_SIZE]：**供 **Update** 保留扇区数据，也供安全写保存目标扇区镜像。W25Q64_RMW_BUF_SIZE的值要大于等于芯片擦除粒度（W25Q64 为 4096）。因为 **Update** 要擦除，擦除的最小大小就是一扇区。

- **s_wal_seq：** 安全写时用于递增的记录序号。该记录可以保证写出问题时可以将最新数据恢复到目标区，详细实现见[wal_find_latest的实现](#58-wal_find_latest的实现)

- **编译期检查：** w25q64_wal_hdr_t 必须为 32B；日志区大小需按扇区对齐，槽位大小需能容纳记录头和 4KB 镜像，槽位数量不能超出日志区，保证日志区和用户区不会相互影响。这些都是 typedef char ...[cond ? 1 : -1] 技巧，不满足时编译报错
![编译期检查](images/编译期检查.PNG) 

## 3. 内部具体实现
### 3.1 map_error的实现
作用：把 SFUD 的错误码转换成服务层错误码 
```c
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
``` 
实现：err是SFUD库的错误码，通过switch语句一一转化为服务层错误码 

### 3.2 check_ready的实现
作用：检查sfud模块是否初始化完成
```c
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
```
实现：sfud库的初始化是否完成可以通过判断s_flash中的init_ok是否置一

### 3.3 check_range_chip和check_range_user的实现 
作用：越界检查，避免写入的地址和长度超过Flash容量大小

两个越界检查，一个`check_range_chip`是检查是否超过Flash的容量，一个`check_range_user`是检查用户是否操作在了日志区中。 
```c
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
```
#### 解决用户可访问的写和擦可能会操作在日志区中。
- 方法：在检查是否超过Flash容量的判断基础上，在编写一个判断日志区的函数，并区分好哪些函数调用check_range_chip()和check_range_user()

核心逻辑是：所有会改动 Flash 内容的公开接口都必须走 **check_range_user()**，防止普通用户误擦写日志区；只读接口和内部日志区接口只做芯片物理容量检查 

##### 调用分布

| 调用者 | 调用函数 | 说明 |
| --- | --- | --- |
| `check_range_user()` | `check_range_chip()` | 先做物理越界检查，再叠加日志区保护 |
| `chip_write_raw()` | `check_range_chip()` | 安全写内部接口，专门写日志区 |
| `chip_erase()` | `check_range_chip()` | 安全写内部接口，专门擦日志区 |
| `W25Q64_Verify()` | `check_range_chip()` | 只读校验，允许覆盖日志区 |
| `W25Q64_IsErased()` | `check_range_chip()` | 只读检查，需要能检查日志区是否空白 |
| `W25Q64_Read()` | `check_range_chip()` | 只读接口，允许读取日志区 |
| `W25Q64_WriteRaw()` | `check_range_user()` | 写操作，禁止写入日志区 |
| `W25Q64_Write()` | `check_range_user()` | 写操作，禁止写入日志区 |
| `W25Q64_EraseWrite()` | `check_range_user()` | 擦写操作，禁止写入日志区 |
| `W25Q64_Update()` | `check_range_user()` | RMW 部分更新，禁止写入日志区 |
| `W25Q64_Erase()` | `check_range_user()` | 扇区擦除，禁止擦除日志区 |
| `W25Q64_SafeWrite()` | `check_range_user()` | 用户数据写入口，先拒绝越界和日志区 |

不调用这两个函数的接口：

- `W25Q64_InitEx()` / `W25Q64_Init()` / `W25Q64_GetInfo()`：不涉及地址访问。
- `W25Q64_ChipErase()`：整片擦除，本身就要包含日志区。
- `W25Q64_Recover()`：通过 `wal_check_ready()` / `wal_check_target()` 自行校验日志区与目标扇区合法性。

```
用户可访问的“写/擦”接口 ──► check_range_user()
                               ├─ 内部先调 check_range_chip()
                               └─ 再拒绝末尾日志区（W25Q64_ERR_JOURNAL）

只读接口（Read/Verify/IsErased） ──► check_range_chip()
                                      （因为安全写/恢复必须能读、校验日志区）

安全写内部接口（chip_write_raw / chip_erase） ──► check_range_chip()
                                      （它们就是专门操作日志区的）
```

### 3.4 read_chunk和read_raw的实现 
作用：按 W25Q64_IO_CHUNK 分块，连续读取任意长度，失败后按配置重试。

读取数据的流程是**read_raw -> read_chunk**，**read_raw**实现划分每次读长度和更新进度、**read_chunk**实现调用sfud_read和重试。

#### read_chunk

```c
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
```

实现步骤：
1. 尝试次数为 `W25Q64_RETRY_TIMES + 1` 次（`attempt` 从 `0` 到 `W25Q64_RETRY_TIMES`，默认为 2，即最多读 3 次）。
2. 每次调用 `sfud_read()` 读取这一块数据，成功立即返回 `W25Q64_OK`。
3. 失败且还有剩余次数时，延时 `W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS)` 后重试。
4. 全部失败后，把最后一次 SFUD 错误码经 `map_error()` 转换为服务层错误码返回。

#### read_raw

```c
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
```

实现步骤：
1. 循环读取，直到剩余长度 `len` 为 0。
2. 每块长度 `chunk = min(len, W25Q64_IO_CHUNK)`，默认 `W25Q64_IO_CHUNK = 256`，正好等于 W25Q64 的页大小；最后一块可能小于 256 字节。
3. 调用 `read_chunk()` 读取当前块，失败直接向上返回错误，不再继续后续块。
4. 成功后更新 `addr += chunk`、`buf += chunk`、`len -= chunk`，进入下一块。
5. 起始地址和长度都不要求按页对齐，读取命令本身没有页边界限制，分块只是为了控制单次事务时长和重试粒度。

### 3.5 write_chunk和write_raw的实现 
作用：按 W25Q64_IO_CHUNK 分块，连续写入任意长度，失败后按配置重试。

写入数据的流程是**write_raw -> write_chunk**，**write_raw**实现划分每次写长度和更新进度、**write_chunk**实现调用sfud_write和重试。

#### write_chunk

```c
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
```

实现步骤：
1. 尝试次数为 `W25Q64_RETRY_TIMES + 1` 次（`attempt` 从 `0` 到 `W25Q64_RETRY_TIMES`，默认为 2，即最多写 3 次）。
2. 每次调用 `sfud_write()` 写入这一块数据，成功立即返回 `W25Q64_OK`。
3. 失败且还有剩余次数时，延时 `W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS)` 后重试。
4. 全部失败后，把最后一次 SFUD 错误码经 `map_error()` 转换为服务层错误码返回。

#### write_raw
```c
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
```

实现步骤：
1. 循环写入，直到剩余长度 `len` 为 0。
2. 每块长度 `chunk = min(len, W25Q64_IO_CHUNK)`，默认 `W25Q64_IO_CHUNK = 256`，正好等于 W25Q64 的页大小；最后一块可能小于 256 字节。
3. 调用 `write_chunk()` 写入当前块，失败直接向上返回错误，不再继续后续块。
4. 成功后更新 `addr += chunk`、`buf += chunk`、`len -= chunk`，进入下一块。
5. 起始地址/长度无需页对齐，SFUD 内部会按 256 字节页拆分，分块只是控制单次事务粒度和重试粒度。

> 注意：内部实现的读写函数只是实现对Flash设备进行读写数据的操作，具体的读写限制、扇区分块写、单独修改部分扇区数据等逻辑操作在上层的API中完成，这里仅提供纯粹的读写接口。

### 3.6 erase_sectors的实现 
作用：擦除，失败后按配置重试。
```c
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
```

实现步骤：
1. 尝试次数为 `W25Q64_RETRY_TIMES + 1` 次（`attempt` 从 `0` 到 `W25Q64_RETRY_TIMES`，默认为 2，即最多擦 3 次）。
2. 每次调用 `sfud_erase()` 擦除这一块数据所在扇区，成功立即返回 `W25Q64_OK`。
3. 失败且还有剩余次数时，延时 `W25Q64_DELAY_MS(W25Q64_RETRY_DELAY_MS)` 后重试。
4. 全部失败后，把最后一次 SFUD 错误码经 `map_error()` 转换为服务层错误码返回。

> 注意：数据所处的地址和大小会影响擦除的范围，如果数据在两个扇区之间那这两个扇区都会被擦除，sfud库的API 说明有指出。

## 4. API的具体实现

### 4.1 W25Q64_Verify和W25Q64_IsErased的实现
作用：提供检验方法，帮助调试和检测是否正常写入数据。**W25Q64_Verify**是写完后读回校验，**W25Q64_IsErased**是读回确认全 0xFF。

```c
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

w25q64_err_t W25Q64_IsErased(uint32_t addr, uint32_t len)
{
        ...//和W25Q64_Verify一致
		// 比较
        for (i = 0; i < chunk; i++) 
		{
            if (s_io_buf[i] != 0xFFU) 
			{
                return W25Q64_ERR_NOT_ERASED;
            }
        }
        ...//和W25Q64_Verify一致
}
```

实现步骤：
1. 参数检查：`data == NULL` 且 `len != 0` 时返回 `W25Q64_ERR_PARAM`。
2. 调用 `check_range_chip()` 做芯片容量越界检查（只读接口，允许校验日志区）。
3. 循环读取，`done` 记录已校验字节数，直到 `done == len`；`len == 0` 时直接返回 `W25Q64_OK`。
4. 每轮 `chunk = min(len - done, W25Q64_IO_CHUNK)`，调用 `read_chunk(addr + done, s_io_buf, chunk)` 读入共享缓冲区，读取失败直接返回错误。
5. 逐字节比较 `s_io_buf[i]` 与 `src[done + i]`/`0xFF`，发现不一致立即返回 `W25Q64_ERR_VERIFY`/`W25Q64_ERR_NOT_ERASED`。
6. 比较通过后 `done += chunk` 进入下一块，全部一致返回 `W25Q64_OK`。

> 两个函数都不直接调用 `sfud_read()`，而是复用带重试的 `read_chunk()`，并共用静态缓冲区 `s_io_buf` 以减少栈占用；按块校验可以在发现第一个错误字节时提前返回。

### 4.2 rounded_erase_range的实现
作用：把 [addr, addr+len) 向外取整到扇区边界，并限制在芯片容量内。
```c
#if (W25Q64_VERIFY_AFTER_ERASE != 0)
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
```
实现步骤：
1. 获取最小擦除单位`gran`。
2. 向下取`addr`当前扇区起始地址`*start`。
3. 向上取`addr + len`最后扇区结束地址`*end`。

> 该函数是在调用 W25Q64_IsErased 前将用户的地址和长度扩展到扇区级大小，这样W25Q64_IsErased可以正确检测，因为最小擦除大小是扇区大小。

### 4.3 W25Q64_InitEx和W25Q64_Init的实现
作用：初始化sfud库，sfud中会初始化SPI等配置。

```c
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

w25q64_err_t W25Q64_Init(void)
{
	//现只有一个FLASH，之后可以在此添加多个FLASH。
    return W25Q64_InitEx(0);
}
```

实现步骤：

**`W25Q64_InitEx()`**
1. 调用 `sfud_init()` 初始化 SFUD 库（内部经 `sfud_port.c` 配置 SPI 并识别芯片）；失败则把 `s_flash` 置 NULL，并返回 `map_error()` 转换后的错误码。
2. 调用 `sfud_get_device(index)` 从 SFUD 设备表取出设备指针存入 `s_flash`；若指针为空或 `init_ok` 未置位，则 `s_flash = NULL` 并返回 `W25Q64_ERR_NOT_FOUND`。
3. 当 `W25Q64_SAFE_JOURNAL_START != 0` 时执行上电自动恢复 `W25Q64_Recover()`：如果上次在日志提交后、写目标或置 `done` 前掉电，这一步会重放日志补完数据；恢复失败直接返回该错误码，但保留 `s_flash`（芯片本身仍可用）。
4. 全部成功返回 `W25Q64_OK`。

**`W25Q64_Init()`**
1. 默认设备只有一个，直接返回 `W25Q64_InitEx(0)`；后续支持多 Flash 时可在此处扩展。

```c
// sfud_init()方法是遍历设备树上的Flash设备对其赋值。你也自己定义设备信息来初始化。
sfud_flash W25Q64Flash = {
        .name = "W25Q64",
        .spi.name = "SPI1",
        .chip = { "W25Q64", SFUD_MF_ID_WINBOND, 0x40, 0x17, 8L * 1024L * 1024L, SFUD_WM_PAGE_256B, 4096, 0x20 } };
......
sfud_device_init(&W25Q64Flash);
......
```

### 4.4 W25Q64_GetInfo的实现
作用：提供用户当前Flash芯片的信息，用于调试。

```c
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
```
实现步骤：
1. 检测是否初始化成功`check_ready`和参数
    info->capacity = s_flash->chip.capacity;
2. 将`s_flash->chip`赋值给`info`

> 注意：SFUD_WM_PAGE_256B是W25Q64的最小页编程，如果是其他的芯片要修改SFUD_WM_PAGE_256B为对应的最小页编程，否则返回 1 作为保守的字节粒度

### 4.5 W25Q64_Read的实现
作用：读取任意地址和长度(在Flash容量内)的数据。
```c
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

```
实现步骤：
1. 参数检查：`buf == NULL` 且 `len != 0` 时返回 `W25Q64_ERR_PARAM`。
2. 调用 `check_range_chip()` 做芯片容量越界检查（只读接口，允许读取日志区）。
3. `len == 0` 视为空操作，直接返回 `W25Q64_OK`。
4. 调用 `read_raw(addr, buf, len)` 完成读取：内部按 `W25Q64_IO_CHUNK` 分块，每块经 `read_chunk()` 调用 `sfud_read()` 并带失败重试；任一块失败则返回对应错误码，全部成功返回 `W25Q64_OK`。

读取流程
```
W25Q64_Read()
  └─ 参数检查（data == NULL && len != 0）
  └─ check_range_chip()          物理容量越界检查
  └─ read_raw()
       └─ read_chunk()               失败重试
            └─ sfud_read()
```
> 读取数据的限制没有写入的那么多，只需要注意读取的地址和长度不要超过Flash容量大小即可。

### 4.6 写入函数的实现
写入函数有**W25Q64_WriteRaw、W25Q64_Write、W25Q64_EraseWrite、W25Q64_Update、W25Q64_SafeWrite(具体实现详见[w25q64_safewrite的实现](#62-w25q64_safewrite的实现))** 。

不同的写入函数对应不同的需求：
- **W25Q64_WriteRaw：** 快速写入数据，只做越界检测。适合已经确认目标区为擦除态的大块连续写，出问题不报错但快。
- **W25Q64_Write：** 普通写入数据，可以根据配置确定是否检测目标区全0xFF和写完后会读回比较，适合根据情况灵活调用。
- **W25Q64_EraseWrite：** 擦写数据，会将目标区先擦再写，可以根据配置确定是否写完后会读回比较，适合需要确保数据正常写入的情况，比较安全和慢。
- **W25Q64_Update：** 读-改-擦-写数据，可以根据配置确定是否写完后会读回比较，适合需要修改部分数据但不影响同一扇区其他数据的情况，安全但会慢。
- **W25Q64_SafeWrite：** 保护安全写数据，先把目标扇区镜像写入日志区再写目标区，写目标区途中出问题可由 `W25Q64_Recover()` 恢复，适合保存一些重要的小型数据，安全高但慢很多。

#### 4.6.1 W25Q64_WriteRaw的实现
作用：快速写入数据
```c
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
```

实现步骤：
1. 参数检查：`data == NULL` 且 `len != 0` 时返回 `W25Q64_ERR_PARAM`。
2. 调用 `check_range_user()` 校验地址范围：先做芯片容量越界检查（内部调 `check_range_chip()`），再拒绝落在末尾日志区的操作（返回 `W25Q64_ERR_JOURNAL`）。
3. `len == 0` 视为空操作，直接返回 `W25Q64_OK`。
4. 调用 `write_raw(addr, data, len)` 执行写入：内部按 `W25Q64_IO_CHUNK` 分块，每块经 `write_chunk()` 调用 `sfud_write()` 并带失败重试（页拆分由 SFUD 完成）。
5. 该函数不做"是否已擦除"检查，也不做写完读回校验，任一块写入失败直接返回错误码，全部成功返回 `W25Q64_OK`。

写入流程：
```
W25Q64_WriteRaw()
  └─ 参数检查（data == NULL && len != 0）
  └─ check_range_user()
       ├─ check_range_chip()          物理容量越界检查
       └─ 拒绝日志区 [capacity-64KB, capacity)，返回 W25Q64_ERR_JOURNAL
  └─ write_raw()
       └─ write_chunk()               失败重试
            └─ sfud_write()
```

#### 4.6.2 W25Q64_Write的实现
作用：普通写入数据
```c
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
```

实现步骤：
1. 参数检查：`data == NULL` 且 `len != 0` 时返回 `W25Q64_ERR_PARAM`。
2. 调用 `check_range_user()` 校验地址范围：先做芯片容量越界检查（内部调 `check_range_chip()`），再拒绝落在末尾日志区的操作（返回 `W25Q64_ERR_JOURNAL`）。
3. `len == 0` 视为空操作，直接返回 `W25Q64_OK`。
4. 调用 `write_raw(addr, data, len)` 执行写入：内部按 `W25Q64_IO_CHUNK` 分块，每块经 `write_chunk()` 调用 `sfud_write()` 并带失败重试（页拆分由 SFUD 完成）。
5. 该函数根据配置决定"是否已擦除"检查和写完读回校验，任一块写入失败直接返回错误码，全部成功返回 `W25Q64_OK`。

写入流程：
```
W25Q64_Write()
  └─ 参数检查（data == NULL && len != 0） → 返回 W25Q64_ERR_PARAM
  └─ check_range_user()
       ├─ check_range_chip()          物理容量越界检查
       └─ 拒绝日志区 [capacity-64KB, capacity) → 返回 W25Q64_ERR_JOURNAL
  └─ len == 0 → 返回 W25Q64_OK
  └─ [W25Q64_CHECK_BEFORE_WRITE = 1] W25Q64_IsErased(addr, len)
       └─ 目标区不是全 0xFF → 返回 W25Q64_ERR_NOT_ERASED（不会写入）
  └─ write_raw(addr, data, len)
       └─ 按 W25Q64_IO_CHUNK 分块
            └─ write_chunk()          每块失败重试 W25Q64_RETRY_TIMES 次
                 └─ sfud_write()      SFUD 内部按 256B 页拆分、写使能、忙等待
  └─ [W25Q64_VERIFY_AFTER_WRITE = 1] W25Q64_Verify(addr, data, len)
       └─ 读回不一致 → 返回 W25Q64_ERR_VERIFY
  └─ 返回 W25Q64_OK
```
#### 4.6.3 W25Q64_EraseWrite的实现
作用：在写数据前先擦除旧数据，保证写入正确数据。
```c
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
```

实现步骤：
1. 参数检查：`data == NULL` 且 `len != 0` 时返回 `W25Q64_ERR_PARAM`。
2. 调用 `check_range_user()` 校验地址范围：先做芯片容量越界检查（内部调 `check_range_chip()`），再拒绝落在末尾日志区的操作（返回 `W25Q64_ERR_JOURNAL`）。
3. `len == 0` 视为空操作，直接返回 `W25Q64_OK`。
4. 调用 `W25Q64_Erase(addr, len)` 执行擦除：内部`erase_sectors()` 擦除覆盖到的扇区（SFUD 向外取整到 4KB 扇区边界），开启 `W25Q64_VERIFY_AFTER_ERASE` 时会读回确认全 0xFF。擦除失败直接返回错误码。
5. 调用 `write_raw(addr, data, len)` 执行写入：内部按 `W25Q64_IO_CHUNK` 分块，每块经 `write_chunk()` 调用 `sfud_write()` 并带失败重试（页拆分由 SFUD 完成）。
6. 该函数根据配置决定写完读回校验，擦除失败返回错误码，全部成功返回 `W25Q64_OK`。


擦写流程：
```
W25Q64_EraseWrite()
  └─ 参数检查（data == NULL && len != 0） → 返回 W25Q64_ERR_PARAM
  └─ check_range_user()
       ├─ check_range_chip()          物理容量越界检查
       └─ 拒绝日志区 [capacity-64KB, capacity) → 返回 W25Q64_ERR_JOURNAL
  └─ len == 0 → 返回 W25Q64_OK
  └─ W25Q64_Erase()     擦除扇区
  └─ write_raw(addr, data, len)
       └─ 按 W25Q64_IO_CHUNK 分块
            └─ write_chunk()          每块失败重试 W25Q64_RETRY_TIMES 次
                 └─ sfud_write()      SFUD 内部按 256B 页拆分、写使能、忙等待
  └─ [W25Q64_VERIFY_AFTER_WRITE = 1] W25Q64_Verify(addr, data, len)
       └─ 读回不一致 → 返回 W25Q64_ERR_VERIFY
  └─ 返回 W25Q64_OK
```

#### 4.6.4 W25Q64_Update的实现
作用：修改 Flash 中 `[addr, addr+len)` 的数据，同时保留同一扇区中未被覆盖的其他字节。由于 NOR Flash 写前必须按扇区擦除，不能直接覆盖旧字节，所以采用**读-改-擦-写（RMW）**：先读出整个扇区，在 RAM 中改掉要更新的部分，擦除扇区后再整体写回。支持地址不对齐、长度不按扇区对齐以及跨多个扇区。

```c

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
```

实现步骤：

1. **参数与范围检查**
   - `src == NULL` 且 `len != 0` → 返回 `W25Q64_ERR_PARAM`。
   - 调用 `check_range_user(addr, len)`：先经 `check_range_chip()` 检查芯片容量，再拒绝落在末尾日志区的操作（返回 `W25Q64_ERR_JOURNAL`），正常数据不可以写进日志区。
   - `len == 0` → 直接返回 `W25Q64_OK`。

2. **获取擦除粒度并检查缓冲区**
   - `gran = s_flash->chip.erase_gran`（W25Q64 为 4096）。
   - `gran == 0` → 返回 `W25Q64_ERR_NOT_FOUND`（芯片参数异常）。
   - `gran > W25Q64_RMW_BUF_SIZE` → 返回 `W25Q64_ERR_NO_MEM`，因为部分扇区更新必须能把整个扇区读入 `s_rmw_buf`。

3. **快速路径（整扇区对齐）**
   - 若 `addr % gran == 0` 且 `len % gran == 0`，说明更新范围正好覆盖完整扇区，不需要保留扇区内旧数据。
   - 直接调用 `W25Q64_EraseWrite(addr, data, len)`：内部先擦后写并校验。
   - 若地址/长度还满足 32KB/64KB 块对齐，SFUD 会根据 SFDP 擦除器表自动选用 `0x52`/`0xD8` 大块擦除命令。

4. **慢速路径（RMW，逐扇区处理）**
   - `end = addr + len` 是用户数据范围的结束地址（不包含）。
   - 循环变量 `sector` 从 `addr` 向下对齐到扇区边界开始：`sector = addr - (addr % gran)`，每次 `+ gran`，直到 `sector >= end`。

5. **写后校验**
   - 若 `W25Q64_VERIFY_AFTER_WRITE != 0`，调用 `W25Q64_Verify(addr, data, len)`，只校验用户请求的 `[addr, addr+len)`，不校验保留的邻居字节；不一致返回 `W25Q64_ERR_VERIFY`。
   - 否则返回 `W25Q64_OK`。

循环之间变量的关系：
```
            第一轮                                    第二轮
sector ────────────────── sector_end(sector) ────────────────── sector_end
              addr ──────────────────────────────────── end
        copy_start ───────   copy_end/start  ────────── copy_end
                  src_off = 0                src_off = copy_start - addr
```

循环内计算当前扇区的覆盖关系：
| 变量 | 含义 / 计算方式 |
| --- | --- |
| `copy_start` | 本扇区中新数据第一个要改的字节：`max(addr, sector)` |
| `copy_end` | 本扇区中新数据最后一个要改字节之后的位置：`min(end, sector + gran)` |
| `src_off` | 对应 `data` 缓冲区中的偏移：`copy_start - addr` |
| `sector_end` | 本扇区结束地址：`sector + gran` |
| `sector_len` | 本扇区实际长度，正常等于 `gran`；若芯片容量不是粒度整数倍，最后一块取 `capacity - sector` 防止越界 |

   - **变量关系示例**：假设 `gran = 4096`，更新 `addr = 0x3FF0`、`len = 0x20`：
     - 第一轮 `sector = 0x3000`：`copy_start = 0x3FF0`，`copy_end = 0x4010` 被截为 `0x4000`，`src_off = 0`，涉及 16 字节，属于部分覆盖；
     - 第二轮 `sector = 0x4000`：`copy_start = 0x4000`，`copy_end = 0x4010`，`src_off = 0x10`，涉及后 16 字节，也属于部分覆盖；
     - 两个扇区都走 RMW 分支，各自保留未修改的邻居数据。

   - **整扇区覆盖判断**：`copy_start == sector && copy_end == sector_end`，说明本扇区所有字节都被新数据覆盖，直接 `W25Q64_Erase(sector, gran)` 后 `write_raw(sector, src + src_off, gran)`，省去读旧扇区。
   - **部分扇区覆盖（核心 RMW）**：
     1. `read_raw(sector, s_rmw_buf, sector_len)`：把旧扇区完整读入静态缓冲区 `s_rmw_buf`；
     2. `memcpy(&s_rmw_buf[copy_start - sector], src + src_off, copy_end - copy_start)`：在缓冲区中只替换被覆盖的那一段，其余字节保持旧值；
     3. `W25Q64_Erase(sector, sector_len)`：擦除整个扇区；
     4. `write_raw(sector, s_rmw_buf, sector_len)`：把修改后的完整扇区写回 Flash。
   - 任一读/擦/写步骤失败立即返回对应错误码。

代码路径：

```
W25Q64_Update()
  ├─ check_range_user() → check_range_chip() / 日志区检查
  ├─ [整扇区对齐] W25Q64_EraseWrite()
  │                    ├─ W25Q64_Erase() → erase_sectors() → sfud_erase()
  │                    ├─ write_raw() → write_chunk() → sfud_write()
  │                    └─ [VERIFY_AFTER_WRITE] W25Q64_Verify() → read_chunk() → sfud_read()
  └─ [非对齐] 逐扇区循环 for (sector = align_down(addr); sector < end; sector += gran)
       ├─ [本扇区全被覆盖] W25Q64_Erase() + write_raw(sector, src + src_off, gran)
       └─ [部分覆盖 RMW]
            ├─ read_raw(sector, s_rmw_buf, sector_len)          读出旧扇区
            ├─ memcpy(&s_rmw_buf[copy_start - sector], ...)     修改缓冲区
            ├─ W25Q64_Erase(sector, sector_len)                 擦除扇区
            └─ write_raw(sector, s_rmw_buf, sector_len)         整体写回
  └─ [VERIFY_AFTER_WRITE] W25Q64_Verify(addr, data, len)
```

> 注意：`s_rmw_buf` 是模块内静态缓冲区，不是线程/可重入安全的；RMW 过程中若掉电，目标扇区可能处于“已擦除但未写回”的丢失状态，需要断电安全时应使用 `W25Q64_SafeWrite()`。




### 4.7  擦除函数的实现
擦除函数分**W25Q64_Erase**和**W25Q64_ChipErase**，分别是按范围擦和全擦。
#### 4.7.1 W25Q64_Erase的实现
作用：擦除覆盖 `[addr, addr+len)` 的所有扇区。SFUD 会向外取整到扇区边界，因此可能多擦除同一扇区的相邻数据；允许跨页、跨扇区，但禁止擦除末尾日志区。

```c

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
```

实现步骤：

1. 调用 `check_range_user()` 校验地址范围：先做芯片容量越界检查（内部调 `check_range_chip()`），再拒绝落在末尾日志区的操作（返回 `W25Q64_ERR_JOURNAL`）。

2. **执行擦除**
   - 调用 `erase_sectors(addr, len)`：内部调用 `sfud_erase()`，失败时按 `W25Q64_RETRY_TIMES` 重试并延时 `W25Q64_RETRY_DELAY_MS`。
   - 擦除范围会向外取整到扇区边界：例如 `addr = 0x1001`、`len = 10` 时，`0x1000` 整个 4KB 扇区都会被擦除。
   - 若范围满足 32KB/64KB 块对齐，SFUD 会根据 SFDP 擦除器表自动选用 `0x52` / `0xD8` 大块擦除命令；否则按 4KB 扇区逐块擦除。
   - 任一扇区擦除失败立即返回对应错误码。

3. 该函数根据配置决定写完读回校验，擦除失败返回错误码，全部成功返回 `W25Q64_OK`。

擦除流程：
```
W25Q64_Erase()
  └─ check_range_user()
       ├─ check_range_chip()          物理容量越界检查
       └─ 拒绝日志区 [capacity-64KB, capacity) → 返回 W25Q64_ERR_JOURNAL
  └─ len == 0 → 返回 W25Q64_OK
  └─ erase_sectors(addr, len)
       └─ sfud_erase()                失败重试 W25Q64_RETRY_TIMES 次，SFUD 内部自动对齐扇区
  └─ [W25Q64_VERIFY_AFTER_ERASE = 1]
       ├─ rounded_erase_range(addr, len, &start, &end)   计算实际擦除范围
       └─ W25Q64_IsErased(start, end - start)
            └─ 存在非 0xFF 字节 → 返回 W25Q64_ERR_NOT_ERASED
  └─ 返回 W25Q64_OK
```

#### 4.7.2 W25Q64_ChipErase的实现
作用：整片擦除（命令 `0xC7`），把包括末尾日志区在内的全部 8MB 数据清零为 `0xFF`；W25Q64 耗时可达几十秒。不需要参数，也不经过 `check_range_user()`，因为整片擦除本来就要包含日志区。

```c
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
```

实现步骤：

1. 调用 `check_ready()` 确认模块可用：`s_flash == NULL` 返回 `W25Q64_ERR_NOT_INIT`，`!init_ok` 返回 `W25Q64_ERR_NOT_FOUND`。
2. 调用 `sfud_chip_erase(s_flash)`：向芯片发送整片擦除指令 `0xC7`，SFUD 内部循环读取状态寄存器 `BUSY` 位等待擦除完成。
3. 用 `map_error()` 把 SFUD 返回码转换为服务层错误码后返回；成功返回 `W25Q64_OK`。

整片擦除流程：

```
W25Q64_ChipErase()
  └─ check_ready()
       ├─ s_flash == NULL → 返回 W25Q64_ERR_NOT_INIT
       └─ !s_flash->init_ok → 返回 W25Q64_ERR_NOT_FOUND
  └─ sfud_chip_erase(s_flash)
       └─ 发送 0xC7 命令，轮询 BUSY 位等待整片擦除完成
  └─ map_error() → 返回 W25Q64_OK / 错误码
```

> 注意：整片擦除会同时清掉用户区和安全写日志区，调用前需确认日志里没有需要 `W25Q64_Recover()` 重放的未完成记录（如有应先调用 `W25Q64_Recover()`）；擦除期间不能进行其他读写操作。

## 5. 安全写的内部具体实现

### 5.1 chip_write_raw和chip_erase的实现
作用：这两个个函数是提供给日志区进行写和擦除操作的，只有安全写相关的可以调用。用这两个函数来区分开普通用户和写日志区的判断条件。

```c
static w25q64_err_t chip_write_raw(uint32_t addr, const uint8_t *data, uint32_t len)
{
    w25q64_err_t err;
	
	err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
		return err;
	
    return write_raw(addr, data, len);
}

static w25q64_err_t chip_erase(uint32_t addr, uint32_t len)
{
    w25q64_err_t err;
	
	err = check_range_chip(addr, len);
    if (err != W25Q64_OK) 
		return err;
	
    return erase_sectors(addr, len);
}
```
实现步骤：
1. 调用`check_range_chip`进行检测，而不是`check_range_user`。日志区的改写只需判断容量大小。
2. 检查通过后，分别交给底层 `write_raw()` / `erase_sectors()` 执行实际写入/擦除（内部同样有失败重试）。

#### 调用关系
| 被调用函数 | 调用者 | 用途 |
| --- | --- | --- |
| `chip_write_raw()` | `wal_write_hdr()` | 写 32B 记录头 |
| `chip_write_raw()` | `wal_program_byte()` | 写 `commit` / `done` 单字节标记 |
| `chip_write_raw()` | `W25Q64_SafeWrite()` | 写 4KB 扇区镜像到日志槽位 |
| `chip_erase()` | `W25Q64_SafeWrite()` | 日志槽位全满时整块擦除日志区 |

> 仅安全写子系统（WAL）内部调用，普通读写接口不会调用这两个函数。

### 5.2 wal_crc16的实现
作用：计算CRC，确保日志区的记录头写入Flash设备无误。采用的是**CRC16-CCITT**，初值 0xFFFF 
```c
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
```
实现步骤：
1. `crc`的值为`0xFFFF`,然后对数据字节进行处理。
2. 对于每个字节，先将其左移八位然后与CRC寄存器进行异或操作。
3. 在字节处理的内部循环中，根据CRC寄存器最高位的状态决定是否进行异或操作。
4. 下一次CRC计算可以拿上一次的结果值来异或。

### 5.3 wal_record_crc的实现
作用：计算记录头和数据的CRC
```c
static uint16_t wal_record_crc(const w25q64_wal_hdr_t *hdr, const uint8_t *image)
{
	//先算头的前 16 字节的CRC，在将CRC与镜像计算最终CRC
    uint16_t crc = wal_crc16(0xFFFFu, (const uint8_t *)hdr, 16u);

    return wal_crc16(crc, image, W25Q64_SAFE_SECTOR_SIZE);
}
```

实现步骤：
1. 先计算记录头的CRC，在将结果当成初值计算数据的CRC

### 5.4 wal_journal_addr和wal_slot_addr的实现
作用：计算日志区起始地址和槽位初始地址
```c
static uint32_t wal_journal_addr(void)
{
    return s_flash->chip.capacity - W25Q64_SAFE_JOURNAL_SIZE;
}

static uint32_t wal_slot_addr(uint32_t index)
{
    return wal_journal_addr() + index * W25Q64_WAL_SLOT_SIZE;
}
```
实现步骤：

1. 日志区的起始地址由 `wal_journal_addr()` 计算（`capacity - W25Q64_SAFE_JOURNAL_SIZE`）。
2. 第 `index` 个槽位地址由 `wal_slot_addr()` 计算（`日志区起始 + index * W25Q64_WAL_SLOT_SIZE`）。

### 5.5 wal_check_ready的实现
作用：安全写对芯片和 RAM 缓冲区的要求
```c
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
```
实现步骤：
1. 调用 `check_ready()` 确认模块已初始化且 SFUD 已识别芯片：`s_flash == NULL` 返回 `W25Q64_ERR_NOT_INIT`，`!init_ok` 返回 `W25Q64_ERR_NOT_FOUND`。
2. 检查芯片容量必须大于日志区大小：`capacity <= W25Q64_SAFE_JOURNAL_SIZE` 时没有可用用户区，返回 `W25Q64_ERR_NO_MEM`。
3. 检查芯片最小擦除粒度必须等于单次安全写保护的扇区大小：`erase_gran != W25Q64_SAFE_SECTOR_SIZE` 返回 `W25Q64_ERR_NO_MEM`，保证一次安全写正好对应一个擦除扇区。
4. 检查容量和日志区大小都能被擦除粒度整除：任一个 `% erase_gran != 0` 返回 `W25Q64_ERR_NO_MEM`，保证日志区与用户区边界落在扇区边界上，SFUD 擦除取整时不会跨界。
5. 检查 RMW 缓冲区足够大：`W25Q64_RMW_BUF_SIZE < W25Q64_SAFE_SECTOR_SIZE` 返回 `W25Q64_ERR_NO_MEM`，因为安全写需要在 `s_rmw_buf` 中构造完整的 4KB 扇区镜像。
6. 全部检查通过返回 `W25Q64_OK`。

### 5.6 wal_read_hdr和wal_write_hdr的实现
作用：读取和记录记录头。
```c
static w25q64_err_t wal_read_hdr(uint32_t slot, w25q64_wal_hdr_t *hdr)
{
	// sizeof 的操作数是类型, *hdr 的类型是 w25q64_wal_hdr_t
    return W25Q64_Read(slot, (uint8_t *)hdr, (uint32_t)sizeof(*hdr));
}

static w25q64_err_t wal_write_hdr(uint32_t slot, const w25q64_wal_hdr_t *hdr)
{
    return chip_write_raw(slot, (const uint8_t *)hdr, (uint32_t)sizeof(*hdr));
}
```
实现步骤：
1. 读取/写入记录头，`slot`由`wal_slot_addr()`确定，`(uint32_t)sizeof(*hdr)`是记录头大小`32`,读取/写入`slot`地址的`32`字节到记录头`(uint8_t *)hdr`中。

> 说明：`w25q64_wal_hdr_t *hdr` 是指向 `w25q64_wal_hdr_t` 结构体的指针，调用时传入的是记录头变量的地址（如 `&hdr`）。`sizeof` 的操作数既可以是类型名，也可以是表达式；这里用的是表达式 `*hdr`，即对指针解引用得到 `w25q64_wal_hdr_t` 类型的结构体对象，`sizeof(*hdr)` 计算的是该结构体的大小（32 字节），而不是指针本身的大小（`sizeof(hdr)` 在 32 位平台上为 4 字节）。`sizeof` 在编译期求值，不会真正访问 `hdr` 指向的内存。

### 5.7 wal_program_byte的实现
作用：用于 commit/done 标记
```c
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
```

实现步骤：
1. 调用专用的`chip_write_raw`进行编写记录头的值。
2. 读回`W25Q64_Read`检测是否写入正确，失败返回`W25Q64_ERR_VERIFY`，成功`W25Q64_OK`。

> commit-> 0xFF：未提交；0x00：日志已完整提交  
>done-> 0xFF：未写目标；0x00：目标已写入

### 5.8 wal_find_latest的实现
作用：查找函数，**wal_find_latest**是查找最后一个已提交的槽位，
```c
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
```
实现步骤：
1. 遍历 0 到 `W25Q64_WAL_SLOT_COUNT - 1` 的所有槽位，用 `wal_slot_addr(i)` 取得第 `i` 个槽位的起始地址。
2. 调用`wal_read_hdr`读取记录头到`&hdr`，读取失败返回错误值。
3. 检查记录头`hdr.magic == W25Q64_WAL_MAGIC、hdr.commit == 0x00u、(*latest < 0) || (hdr.seq > latest_seq)`，符合更新`latest_seq = hdr.seq`,并赋值`*latest = (int32_t)i`。


#### 存在**wal_find_latest()** 遍历槽位时，后出现的下标直接覆盖 **latest**，默认下标越大越新导致的问题。  
存在这个链路： 
```
【旧问题：按槽位下标选最新，可能漏掉更新记录】

15 个槽位写满
      │
      ▼
SafeWrite 整块擦除 64KB 日志区
      │  ✗ 擦到一半掉电
      ▼
低槽位 = 空白 0xFF，高槽位 = 旧的“已提交 + done”记录
      │
      ▼
上电 Recover() → wal_find_latest()
      │  按下标最大选择合法记录 → 选中高槽位旧 done 记录
      ▼
误判“目标已写完”，什么也不做
      │
      ▼
新的 SafeWrite 写入低空槽，并置 commit = 0x00
      │  ✗ 擦写目标扇区途中再次掉电
      ▼
再次上电 Recover() → wal_find_latest()
      │  仍按下标选中高槽位旧 done 记录，漏掉低槽位新 commit 记录
      ▼
目标扇区可能停在“擦了一半”的状态，无法恢复
```

解决：
- 定义全局变量**s_wal_seq**，用于记录记录头记录情况。
- 每次将写记录头时 **hdr.seq = s_wal_seq++**
- **wal_find_latest()** 遍历槽位时，在所有 magic+commit 合法的记录中按 **hdr.seq** 取最大者
- 上电恢复会` wal_find_latest`查找最后一个的槽位，判断`hdr.seq >= s_wal_seq`更新`s_wal_seq`

#### 解决流程图
```
【新方案：用 s_wal_seq 序号选最新，而不是按下标】

写记录头时：hdr.seq = s_wal_seq++        序号单调递增

wal_find_latest() 遍历 i = 0 .. 14：
      │
      ├─ magic != W25Q64_WAL_MAGIC  → 跳过
      ├─ commit != 0x00             → 跳过（未提交或空白）
      ├─ seq <= latest_seq          → 跳过（更旧）
      └─ seq >  latest_seq          → 记录 latest = i，latest_seq = hdr.seq
      │
      ▼
选出所有合法记录中 seq 最大的槽位
      │
      ▼
上电 Recover() 处理该槽位
      ├─ done == 0x00 → 目标已写完，直接返回
      └─ done != 0x00 → 校验 CRC 通过后重放镜像到目标扇区
      │
      ▼
hdr.seq >= s_wal_seq → s_wal_seq = hdr.seq + 1
（掉电重启后序号仍能接着递增，不会回退）
```

### 5.9 wal_find_free的实现
作用：查找第一个完整空白的槽位，*free_index 置 -1 表示全满。
```c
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
```

实现步骤：
1. 先把输出参数 `*free_index` 置为 `-1`，表示默认没有空闲槽位。
2. 遍历 0 到 `W25Q64_WAL_SLOT_COUNT - 1` 的所有槽位，用 `wal_slot_addr(i)` 取得第 `i` 个槽位的起始地址。
3. 调用 `W25Q64_IsErased(slot, W25Q64_WAL_SLOT_SIZE)` 检查**整个槽位**（32B 记录头所在页 + 4KB 镜像，共 4352B）是否全为 `0xFF`。
4. 如果返回 `W25Q64_OK`（整个槽位均为空白），就把 `*free_index = i` 并立即返回 `W25Q64_OK`，找到第一个空闲槽位即可。
5. 如果返回 `W25Q64_ERR_NOT_ERASED`（槽位已被占用），继续检查下一个槽位；如果返回其他错误（读失败），立即向上返回错误码，不能继续往下找。
6. 所有槽位都被占用时返回 `W25Q64_OK`，此时 `*free_index` 仍为 `-1`，由调用者 `W25Q64_SafeWrite()` 判断并整块擦除日志区后从槽位 0 重新开始。

> 注意：必须检查整个槽位而不只是记录头。日志区擦到一半掉电时，可能出现“记录头已擦成 0xFF、镜像还有残留数据”的槽位；只查记录头会误选它，后续写入按位与会把残留数据写坏。

### 5.10 wal_check_target的实现
作用：判断目标扇区必须对齐、在容量内，且不能和日志区重叠。
```c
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
```
实现步骤：
1. 对齐检查：`target % W25Q64_SAFE_SECTOR_SIZE != 0` 时返回 `W25Q64_ERR_RANGE`，目标地址必须从 4KB 扇区边界开始。
2. 容量检查：`target + W25Q64_SAFE_SECTOR_SIZE > s_flash->chip.capacity` 时返回 `W25Q64_ERR_RANGE`，目标扇区不能超出芯片范围。
3. 日志区重叠检查：`target + W25Q64_SAFE_SECTOR_SIZE > wal_journal_addr()` 时返回 `W25Q64_ERR_RANGE`。日志区从 `capacity - 64KB` 开始，目标扇区的结束地址必须不大于日志区起始地址，不能写入日志区。
4. 三项检查全部通过返回 `W25Q64_OK`。

> **wal_check_target 和 wal_check_ready 的区别：** **wal_check_ready**是对“芯片/配置是否满足安全写条件”的静态能力检查，**wal_check_target**是对“这一次要写的目标扇区是否合法”的动态地址检查。

## 6. 安全写API的具体实现
安全写API有**W25Q64_Recover**和**W25Q64_SafeWrite**,**W25Q64_Recover**是负责写失败恢复数据，**W25Q64_SafeWrite**是负责安全写入数据。
### 6.1 W25Q64_Recover的实现
```c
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
```

实现步骤：
1. **检测是否安全写：** `wal_check_ready`
2. **查找最新槽位：** `wal_find_latest(&latest)`
3. **没有记录：** 全新，不需要恢复数据返回`W25Q64_OK`。
4. **读取最新记录头：** 用 `slot = wal_slot_addr((uint32_t)latest)` 算出槽位起始地址，调用 `wal_read_hdr(slot, &hdr)` 读出 32B 记录头；失败直接返回错误码。
5. **更新序号：** 若 `hdr.seq >= s_wal_seq`，执行 `s_wal_seq = hdr.seq + 1`，保证掉电重启后新写入的记录序号仍大于所有旧记录，`wal_find_latest()` 按 `seq` 选最新时不会选错。
6. **已完成判断：** `hdr.done == 0x00` 说明上次目标扇区已经写入完成，直接返回 `W25Q64_OK`，省去一次 4KB 日志读取和 CRC 校验。
7. **记录头长度检查：** `hdr.length != W25Q64_SAFE_SECTOR_SIZE` 时返回 `W25Q64_ERR_VERIFY`，防止异常记录头导致错误重放。
8. **读回日志镜像：** 调用 `W25Q64_Read(slot + W25Q64_WAL_PAYLOAD_OFF, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE)` 把槽位中偏移 256B 处的 4KB 镜像读入 `s_rmw_buf`；读失败直接返回错误。
9. **校验 CRC：** 调用 `wal_record_crc(&hdr, s_rmw_buf)` 重新计算记录头前 16 字节 + 镜像的 CRC，与 `hdr.crc` 不一致则返回 `W25Q64_ERR_VERIFY`。**日志损坏时绝不能拿去擦目标扇区**。
10. **校验目标地址：** 调用 `wal_check_target(hdr.target)`，确保记录里的目标扇区 4KB 对齐、在容量内且不与日志区重叠。
11. **重放镜像：** 调用 `W25Q64_EraseWrite(hdr.target, s_rmw_buf, W25Q64_SAFE_SECTOR_SIZE)` 擦除目标扇区并写入完整镜像（内部会读回校验）；失败返回错误码。
12. **标记完成：** 调用 `wal_program_byte(slot + 19u, 0x00u)` 将记录头的 `done` 字段编程为 `0x00` 并读回确认，防止下次上电重复重放；返回其结果。

上电恢复：
```
W25Q64_InitEx()
  └─ W25Q64_Recover()
       ├─ wal_check_ready()                     检查芯片/缓冲区是否满足安全写条件
       ├─ wal_find_latest(&latest)              遍历 15 个槽位，选 magic+commit 合法且 seq 最大者
       │    └─ latest < 0 → 没有记录，直接返回 W25Q64_OK
       ├─ slot = wal_slot_addr(latest)
       ├─ wal_read_hdr(slot, &hdr)              读 32B 记录头（W25Q64_Read，只读，走 check_range_chip）
       ├─ hdr.seq >= s_wal_seq → s_wal_seq = hdr.seq + 1   续接序号
       ├─ hdr.done == 0x00 → 目标已写完，直接返回 W25Q64_OK
       ├─ hdr.length != W25Q64_SAFE_SECTOR_SIZE → 返回 W25Q64_ERR_VERIFY
       ├─ W25Q64_Read(slot + 256, s_rmw_buf, 4096)   读回镜像（只读，走 check_range_chip）
       ├─ wal_record_crc(&hdr, s_rmw_buf) != hdr.crc → 返回 W25Q64_ERR_VERIFY（不擦目标）
       ├─ wal_check_target(hdr.target)           校验目标 4KB 对齐、未越界、不与日志区重叠
       ├─ W25Q64_EraseWrite(hdr.target, s_rmw_buf, 4096)   擦写目标并校验（走 check_range_user）
       └─ wal_program_byte(slot + 19, 0x00)      置 done 并读回确认（chip_write_raw；读回走 check_range_chip）
```

> 偏移说明：记录头中 `magic` 占 0~3、`seq` 占 4~7、`target` 占 8~11、`length` 占 12~15、`crc` 占 16~17、`commit` 占 18、`done` 占 19；因此 `slot + 19u` 就是 `done` 字节。

### 6.2 W25Q64_SafeWrite的实现
```c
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
```

实现步骤：
1. **参数与范围检查：**
   - `data == NULL` 且 `len != 0` → 返回 `W25Q64_ERR_PARAM`；
   - 调用 `check_range_user(addr, len)`：先查容量越界，再拒绝日志区（`W25Q64_ERR_JOURNAL`）；
   - `len == 0` → 返回 `W25Q64_OK`。
2. **安全写环境检查：** 调用 `wal_check_ready()`，确认芯片容量、擦除粒度、对齐以及 `W25Q64_RMW_BUF_SIZE` 满足安全写条件。
3. **单扇区约束检查：** `offset = addr % W25Q64_SAFE_SECTOR_SIZE`；若 `len > W25Q64_SAFE_SECTOR_SIZE` 或 `len > W25Q64_SAFE_SECTOR_SIZE - offset`（跨扇区）→ 返回 `W25Q64_ERR_PARAM`；然后 `sector = addr - offset` 得到目标扇区基地址。
4. **目标扇区检查：** 调用 `wal_check_target(sector)`，确保 4KB 对齐、未越界且不与日志区重叠。
5. **先处理残留记录：** 调用 `W25Q64_Recover()` 重放上一次可能未完成的写，避免接下来的日志槽分配把它的记录覆盖掉。
6. **构造目标扇区最终 4KB 镜像：**
   - 若 `offset == 0` 且 `len == W25Q64_SAFE_SECTOR_SIZE`（整扇区写），直接 `memcpy(s_rmw_buf, data, 4096)`；
   - 否则先 `W25Q64_Read(sector, s_rmw_buf, 4096)` 读出旧扇区，再 `memcpy(&s_rmw_buf[offset], data, len)` 覆盖被修改的部分，未被修改的字节保留旧值。
7. **分配日志槽位：** 调用 `wal_find_free(&free_index)`；若 `free_index < 0` 表示 15 个槽位全满，调用 `chip_erase(wal_journal_addr(), W25Q64_SAFE_JOURNAL_SIZE)` 整块擦除日志区（走 `check_range_chip`），并把 `free_index` 置 0；随后 `slot = wal_slot_addr((uint32_t)free_index)`。
8. **填写记录头：** 先把 `hdr` 用 `0xFF` 填充（此时 `commit`、`done` 都是 `0xFF`），再设置 `magic = W25Q64_WAL_MAGIC`、`seq = s_wal_seq++`、`target = sector`、`length = W25Q64_SAFE_SECTOR_SIZE`、`crc = wal_record_crc(&hdr, s_rmw_buf)`（只覆盖前 16 字节 + 镜像）。
9. **写日志区：** 先 `wal_write_hdr(slot, &hdr)`，成功后调用 `chip_write_raw(slot + W25Q64_WAL_PAYLOAD_OFF, s_rmw_buf, 4096)` 写入镜像。任一步失败直接返回（目标扇区还没动，这个槽位作废即可）。
10. **读回校验日志完整性：**
    - `wal_read_hdr(slot, &check_hdr)` 读回记录头；
    - `check_crc = wal_crc16(0xFFFFu, (const uint8_t *)&check_hdr, 16u)` 计算记录头前 16 字节 CRC；
    - 循环按 `s_io_buf` 大小分块 `W25Q64_Read` 读回 4KB 镜像并累加 CRC：`check_crc = wal_crc16(check_crc, s_io_buf, chunk)`；
    - 若 `check_hdr.magic != W25Q64_WAL_MAGIC` 或 `check_crc != hdr.crc` → 返回 `W25Q64_ERR_VERIFY`，此时不提交、不碰目标扇区。
11. **提交点：** 调用 `wal_program_byte(slot + 18u, 0x00u)` 将 `commit` 置 0。此后即使断电，上电也能由 `W25Q64_Recover()` 根据日志重放。
12. **写目标扇区：** 调用 `W25Q64_EraseWrite(sector, s_rmw_buf, 4096)` 擦除并写回完整镜像（内部含读回校验）；失败返回错误码（此时记录仍处于已提交未完成状态，下次上电会重试重放）。
13. **标记完成：** 调用 `wal_program_byte(slot + 19u, 0x00u)` 将 `done` 置 0 并读回确认，返回其结果。

安全写入日志区：
```
W25Q64_SafeWrite()
  └─ 参数检查
  └─ check_range_user()                校验用户传入地址，不能落在日志区
  └─ wal_check_ready()                 校验安全写条件
  └─ 确定写一个扇区，不跨扇区
  └─ wal_check_target()                校验目标 4KB 扇区不与日志区重叠
  └─ W25Q64_Recover()
  └─ 构造目标扇区最终 4KB 镜像
  └─ wal_find_free()                   找空白槽索引
       └─ W25Q64_IsErased(slot, 4352)  检查整个槽位是否全 0xFF
  └─ 日志区满时：chip_erase(wal_journal_addr(), 64KB)
  └─ slot = wal_slot_addr()            空白槽位地址
  └─ wal_write_hdr(slot, &hdr)
       └─ chip_write_raw() -> check_range_chip() -> write_raw() -> sfud_write()
  └─ chip_write_raw(slot + 256, 镜像, 4096)
       └─ check_range_chip() -> write_raw() -> sfud_write()
  └─ 读回日志校验 CRC
  └─ wal_program_byte(slot + 18, 0x00)    commit，走 chip_write_raw
  └─ W25Q64_EraseWrite(sector, 镜像, 4096) 写目标扇区（用户区）
  └─ wal_program_byte(slot + 19, 0x00)    done，走 chip_write_raw
```
> 注意：addr 和 len 必须落在同一个 W25Q64_SAFE_SECTOR_SIZE（4KB）扇区内，需要多个扇区写只能分两次执行。

# 许可

## 许可证

本项目基于 MIT 许可证开源，完整条款见 [LICENSE](LICENSE)。

## 第三方组件与版权声明

| 组件 | 说明 | 许可证 / 版权 |
|---|---|---|
| [SFUD](https://github.com/armink/SFUD) | 串行 Flash 通用驱动库，位于 `sfud/` | MIT，Copyright (c) 2016-2018 Armink |
| STM32F10x Standard Peripheral Library | STM32 标准外设库，位于 `Library/`、`Start/` | STMicroelectronics 许可，版权归 ST 所有 |







