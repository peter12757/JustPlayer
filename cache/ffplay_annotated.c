/* ============================================================================
 * 【文件头 / 许可证声明】
 * 这一段是 FFmpeg 官方的版权与许可证声明块。
 * 作者署名为 Fabrice Bellard（FFmpeg 与 ffplay 的最初作者，2003 年创建本项目）。
 * 授权条款为 GNU LGPL 2.1 及后续版本，意味着：可以链接使用 FFmpeg 库，
 * 但修改 FFmpeg 自身源码后必须同样以 LGPL 开源。
 * 注意：FFmpeg 原始许可证声明整体处于一个块注释之内，块内部不能再写入任何
 * 注释定界标记，因此下方 18 行内容逐字保持原样、未追加任何注释。
 * ========================================================================== */
/*
 * Copyright (c) 2003 Fabrice Bellard
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

/* ============================================================================
 * 【Doxygen 文档注释】
 * 这是给 Doxygen 文档生成器识别的 @file / 简介块，声明"本文件是什么"：
 * 一个基于 FFmpeg 各子库（libavformat/libavcodec/libavutil/libswscale/
 * libswresample/libavfilter）搭建的简易媒体播放器。
 * 新版 ffmpeg 中 ffplay 已被重构为"fftools/ffplay.c + fftools/ffplay_renderer.*"
 * 的结构：本文件负责解码管线、时钟同步与 SDL 事件循环，渲染后端被抽到
 * ffplay_renderer 里（可选 opengl / vulkan 等实现）。
 * ========================================================================== */
/**
 * @file
 * simple media player based on the FFmpeg libraries
 */

/* ============================================================================
 * 【头文件包含 · 构建配置与 C 标准库】
 * config.h / config_components.h 由 configure 生成，定义了 HAVE_* 等编译期
 * 开关（例如 HAVE_SYSCTL、CONFIG_AVFILTER），后续代码用 #if 条件编译依赖它们。
 * math.h：fabs/ceil/sin 等数学函数（音视频同步计算大量使用）。
 * limits.h：INT_MAX 等极值常量。
 * signal.h：信号量类型 sig_atomic_t（Ctrl+C 处理变量会用到的原子类型）。
 * stdint.h：int64_t / uint8_t 等定宽整数类型。
 * ========================================================================== */
#include "config.h"                                                      /* 构建系统生成的功能开关宏 */
#include "config_components.h"                                           /* 各组件（编码器/ muxer/滤镜）是否编译进来的开关 */
#include <math.h>                                                        /* 数学函数，同步与绘制波形/频谱时使用 */
#include <limits.h>                                                      /* INT_MAX 等整型极值 */
#include <signal.h>                                                      /* 信号相关类型，用于中断处理 */
#include <stdint.h>                                                      /* 定宽整数类型 int64_t/uint8_t */

/* ============================================================================
 * 【头文件包含 · libavutil 工具库】
 * avstring：字符串裁剪/解析（参数解析、字幕文本处理）。
 * channel_layout：新版声道布局对象 AVChannelLayout（5.x 之后取代旧 channel_layout 位掩码）。
 * mathematics：av_rescale_q 等时间基/有理数换算（pts 单位转换的核心）。
 * mem：av_malloc/av_free 系列内存分配。
 * pixdesc：像素格式描述符 av_pix_fmt_desc_get，用于查帧格式信息。
 * dict：AVDictionary，存放 avformat/编解码器的选项与元数据。
 * fifo：AVFifo 通用先进先出队列，PacketQueue 内部就是用它存 AVPacket。
 * parseutils：av_parse_time/av_parse_ratio 等，解析命令行里 "00:01:02" 之类字符串。
 * samplefmt：采样格式（AVSampleFormat）与每样本字节数 av_get_bytes_per_sample。
 * time：av_gettime/av_gettime_relative，微秒级墙钟，播放时钟的时间基准。
 * bprint：AVBPrint 缓冲区，安全拼接长字符串（如帮助信息、字幕文本）。
 * ========================================================================== */
#include "libavutil/avstring.h"                                          /* 字符串工具函数 */
#include "libavutil/channel_layout.h"                                    /* AVChannelLayout 声道布局定义与操作 */
#include "libavutil/mathematics.h"                                       /* av_rescale_q 等时间戳换算 */
#include "libavutil/mem.h"                                               /* av_malloc/av_mallocz/av_free */
#include "libavutil/pixdesc.h"                                           /* 像素格式描述信息 */
#include "libavutil/dict.h"                                              /* AVDictionary 键值选项字典 */
#include "libavutil/fifo.h"                                              /* AVFifo 泛型队列，包队列的底层容器 */
#include "libavutil/parseutils.h"                                        /* 时间/比例字符串解析 */
#include "libavutil/samplefmt.h"                                         /* 音频采样格式工具 */
#include "libavutil/time.h"                                              /* av_gettime_relative 微秒时钟 */
#include "libavutil/bprint.h"                                            /* AVBPrint 动态字符串缓冲 */
/* ============================================================================
 * 【头文件包含 · 编解码 / 格式 / 设备 / 缩放 / 重采样】
 * avformat.h：解复用器与 AVStream/AVFormatContext/AVPacket，ffplay 的数据入口。
 * avdevice.h：支持设备输入（如 dshow、v4l2），使 ffplay 能播放摄像头/声卡。
 * swscale.h：图像缩放与像素格式转换，字幕位图与视频帧转换会用到。
 * opt.h：AVOption 体系，ffplay 的众多命令行选项直接映射到各库的私有选项。
 * tx.h：libavutil 内置的变换计算库（av_tx_fn），ffplay 用它的 RDFT 做频谱可视化。
 * swresample.h：音频重采样/重布局/格式转换，把解码出的音频变成声卡要求的格式。
 * ========================================================================== */
#include "libavformat/avformat.h"                                        /* 解复用：打开文件、读包、流信息 */
#include "libavdevice/avdevice.h"                                        /* 采集设备输入支持 */
#include "libswscale/swscale.h"                                          /* 图像缩放/像素格式转换上下文 */
#include "libavutil/opt.h"                                               /* AVOption 通用选项读写 */
#include "libavutil/tx.h"                                                /* RDFT 变换，音频频谱可视化用 */
#include "libswresample/swresample.h"                                    /* 音频重采样 SwrContext */

/* ============================================================================
 * 【头文件包含 · libavfilter 滤镜框架】
 * ffplay 并不直接把解码帧送去显示，而是先穿过一条滤镜链：
 * 视频链 buffersrc(输入) -> 用户指定滤镜 -> buffersink(输出)；
 * 音频链同理（用于音量 aformat/atempo 等处理）。
 * buffersrc.h 提供 av_buffersrc_add_frame_flags，buffersink.h 提供
 * av_buffersink_get_frame 系列 API。
 * ========================================================================== */
#include "libavfilter/avfilter.h"                                        /* 滤镜图创建/连接/执行 API */
#include "libavfilter/buffersink.h"                                      /* 滤镜链输出端 sink */
#include "libavfilter/buffersrc.h"                                       /* 滤镜链输入端 src */

/* ============================================================================
 * 【头文件包含 · SDL2 多媒体运行时】
 * ffplay 的窗口、渲染、键盘鼠标事件、音频输出回调全部由 SDL2 提供。
 * SDL.h 引入主接口（SDL_Init/SDL_Event/SDL_Window/SDL_Renderer 等）；
 * SDL_thread.h 引入 SDL_Thread/SDL_mutex/SDL_cond，是本项目所有线程
 * （读包线程、三个解码线程、SDL 音频回调线程）与锁/条件变量的基础。
 * ========================================================================== */
#include <SDL.h>                                                         /* SDL 主头：窗口、渲染、事件、音频 */
#include <SDL_thread.h>                                                  /* SDL 线程、互斥锁、条件变量 */

/* ============================================================================
 * 【头文件包含 · ffmpeg 工程内部公共头】
 * cmdutils.h：ffmpeg 命令行工具的公共设施（选项解析、退出码、
 *             program_name/program_birth_year 的 extern 声明、日志回调等）。
 * ffplay_renderer.h：新版抽离出的渲染后端接口（RenderParams、
 *             video_display_create/display 等），使 ffplay 可切换 SDL/opengl/vulkan。
 * opt_common.h：ffmpeg 工具层通用选项（日志级别、编解码器选项、线程数等）
 *             的解析函数与全局变量。
 * ========================================================================== */
#include "cmdutils.h"                                                    /* 命令行工具公共框架 */
#include "ffplay_renderer.h"                                             /* 渲染后端抽象接口与 RenderParams */
#include "opt_common.h"                                                  /* 通用选项解析（log level、codec opts 等） */

/* ============================================================================
 * 【全局标识信息】
 * 这两个符号由 cmdutils.c 中的帮助/版本打印与日志前缀逻辑引用：
 * program_name 决定 "-h"、版本横幅里显示的程序名；
 * program_birth_year 用于版权行显示年份区间（如 "2003-2026"）。
 * 声明为 const 数组/常量，进程生命周期内不变，无需同步。
 * ========================================================================== */
const char program_name[] = "ffplay";                                    /* 本可执行程序的名字，供版本/帮助信息使用 */
const int program_birth_year = 2003;                                     /* 项目起始年份，用于版权年份区间显示 */

/* ============================================================================
 * 【核心调参宏 · 队列与帧数门限】
 * MAX_QUEUE_SIZE：解码前"压缩数据包队列"的字节上限（15MB）。读包线程
 *   stream_component_open/read_thread 在队列超过该值时会阻塞（并暂停读），
 *   起到反压作用，防止网络慢/解码快时无限吃内存；同时它也是"缓冲足够、
 *   可以开始播放"的判定门限之一。
 * MIN_FRAMES：主从时钟模式下，视频帧队列至少要囤积这么多帧才允许开始
 *   正常显示，用于起播时留出同步余量。
 * EXTERNAL_CLOCK_MIN_FRAMES / MAX_FRAMES：以外部时钟（如直播/采集卡）为
 *   同步基准时，帧队列长度的动态上下界，用于按比例微调外部时钟速度。
 * ========================================================================== */
#define MAX_QUEUE_SIZE (15 * 1024 * 1024)                                /* 包队列最大字节数 15MB，超限则暂停读包 */
#define MIN_FRAMES 25                                                    /* 起播前视频帧队列需囤积的最少帧数 */
#define EXTERNAL_CLOCK_MIN_FRAMES 2                                      /* 外部时钟模式帧队列最小长度 */
#define EXTERNAL_CLOCK_MAX_FRAMES 10                                     /* 外部时钟模式帧队列最大长度 */

/* ============================================================================
 * 【调参宏 · SDL 音频输出缓冲】
 * SDL audio_callback 每次被声卡请求数据时都会回调一次。缓冲太小会导致
 * 回调过于频繁（CPU 开销大、易产生爆音），太大则延迟升高。
 * SDL_AUDIO_MIN_BUFFER_SIZE：把请求的样本数下限钳制到 512。
 * SDL_AUDIO_MAX_CALLBACKS_PER_SEC：期望每秒最多 30 次回调，
 *   audio_open 据此反算 actual_bufsize = freq*2/30 级别的缓冲大小。
 * ========================================================================== */
/* Minimum SDL audio buffer size, in samples. */
#define SDL_AUDIO_MIN_BUFFER_SIZE 512                                    /* SDL 音频缓冲最小样本数（按声道混合后的样本计） */
/* Calculate actual buffer size keeping in mind not cause too frequent audio callbacks */
#define SDL_AUDIO_MAX_CALLBACKS_PER_SEC 30                               /* 音频回调频率上限：每秒 30 次 */

/* ============================================================================
 * 【调参宏 · 音量步进】
 * 键盘上下键调节音量时，每次改变 0.75 dB（对数刻度，符合人耳感知）。
 * 内部音量以 256 为"0dB/原始音量"基准，见 audio_volume 与 volume_up/down。
 * ========================================================================== */
/* Step size for volume control in dB */
#define SDL_VOLUME_STEP (0.75)                                           /* 音量调节步长 0.75 分贝 */

/* ============================================================================
 * 【调参宏 · 音视频同步阈值（单位：秒）】
 * 这些常量被 video_refresh / av_sync 相关逻辑（compute_target_delay）使用。
 * 思路：算出"视频帧 pts 相对参考时钟的偏差"，只有偏差足够大才调整显示延时。
 * AV_SYNC_THRESHOLD_MIN = 0.04s：偏差小于 40ms 时完全不做修正（人眼几乎无感）。
 * AV_SYNC_THRESHOLD_MAX = 0.1s ：偏差大于 100ms 时必须做修正；
 *   两者之间时，阈值会按"当前帧时长"线性内插，短帧用更小的阈值。
 * AV_SYNC_FRAMEDUP_THRESHOLD = 0.1s：若一帧本身的显示时长就超过 100ms
 *   （如极低帧率/图片流），不做"复制帧"补偿，否则会严重卡顿。
 * AV_NOSYNC_THRESHOLD = 10.0s ：偏差超过 10 秒视为时间戳彻底错乱（文件损坏、
 *   换源未 flush），放弃同步并丢弃积压帧重新对齐。
 * ========================================================================== */
/* no AV sync correction is done if below the minimum AV sync threshold */
#define AV_SYNC_THRESHOLD_MIN 0.04                                       /* 偏差下限：小于 40ms 不做同步修正 */
/* AV sync correction is done if above the maximum AV sync threshold */
#define AV_SYNC_THRESHOLD_MAX 0.1                                        /* 偏差上限：大于 100ms 一定做同步修正 */
/* If a frame duration is longer than this, it will not be duplicated to compensate AV sync */
#define AV_SYNC_FRAMEDUP_THRESHOLD 0.1                                   /* 帧时长超过 100ms 时不复制帧来补偿同步 */
/* no AV correction is done if too big error */
#define AV_NOSYNC_THRESHOLD 10.0                                         /* 偏差超过 10 秒认为时间戳异常，放弃同步 */

/* ============================================================================
 * 【调参宏 · 音频重采样限速修正幅度】
 * 当同步偏差在阈值内但需要微调时，ffplay 通过 swr_set_compensation 让
 * 重采样器"吞掉/插入"少量样本（即轻微改变采样率）来收敛偏差。
 * 本宏限制一次最多增删 10% 的样本量，避免音调被明显听到地变化。
 * 使用处：audio_get_signal / resample_audio 计算 samples_inc 与 delta 上限。
 * ========================================================================== */
/* maximum audio speed change to get correct sync */
#define SAMPLE_CORRECTION_PERCENT_MAX 10                                 /* 每次同步补偿最多改变 10% 样本数 */

/* ============================================================================
 * 【调参宏 · 外部时钟速度微调（实时源专用）】
 * 实时流（直播、摄像头）无法回溯，只能用"速度略快/略慢于 1.0"的方式，
 * 让帧队列长度回到目标区间。
 * EXTERNAL_CLOCK_SPEED_MIN/MAX：外部时钟 speed 允许的范围 0.900~1.010。
 * EXTERNAL_CLOCK_SPEED_STEP：每轮调整 0.001（千分之一）的步长。
 * 使用处：read_thread / update_external_clock_speed 的闭环比例控制。
 * ========================================================================== */
/* external clock speed adjustment constants for realtime sources based on buffer fullness */
#define EXTERNAL_CLOCK_SPEED_MIN  0.900                                  /* 外部时钟最小播放速度 */
#define EXTERNAL_CLOCK_SPEED_MAX  1.010                                  /* 外部时钟最大播放速度 */
#define EXTERNAL_CLOCK_SPEED_STEP 0.001                                  /* 外部时钟速度调节步长 */

/* ============================================================================
 * 【调参宏 · 音视频偏差滑动平均窗口】
 * ffplay 不直接用"瞬时偏差"做决策（网络抖动会造成误判），而是维护
 * audio_diff_cum / audio_diff_avg_count 的滑动平均（一阶 IIR 滤波）。
 * AUDIO_DIFF_AVG_NB = 20 表示大约用最近 20 次偏差求平均，
 * audio_diff_avg_coef 即由它算出的滤波系数（见 stream_component_open）。
 * 这样只有"持续性"的偏移才会触发丢帧/等待，瞬时毛刺被平滑掉。
 * ========================================================================== */
/* we use about AUDIO_DIFF_AVG_NB A-V differences to make the average */
#define AUDIO_DIFF_AVG_NB   20                                           /* 音视频偏差滑动平均使用的样本个数 */

/* ============================================================================
 * 【调参宏 · 主循环轮询周期】
 * read_thread / video_refresh 中的事件与刷新节拍（秒）。必须明显小于
 * 一帧时长（例如 60fps 时 1/60≈0.0167s），否则键盘事件响应与逐帧
 * step 模式会明显迟钝；取值 0.01s 即每秒至少轮询 100 次。
 * ========================================================================== */
/* polls for possible required screen refresh at least this often, should be less than 1/fps */
#define REFRESH_RATE 0.01                                                /* 主循环轮询/刷新间隔 10ms */

/* ============================================================================
 * 【调参宏 · 可视化采样缓存】
 * 波形（SHOW_MODE_WAVES）与频谱（SHOW_MODE_RDFT）可视化需要一个环形样本
 * 缓存 sample_array 来累积即将绘制的 PCM 数据。
 * 8*65536 = 524288 个 int16 样本。原作者注明：尺寸必须大到足以覆盖
 * 硬件音频缓冲区大小，否则波形会画不满一屏；并假设"一个解码+重采样后
 * 的音频帧"能整体放得进这个数组。
 * ========================================================================== */
/* NOTE: the size must be big enough to compensate the hardware audio buffersize size */
/* TODO: We assume that a decoded and resampled frame fits into this buffer */
#define SAMPLE_ARRAY_SIZE (8 * 65536)                                    /* 可视化用 PCM 样本缓存容量（约 52 万个 int16 样本） */

/* ============================================================================
 * 【调参宏 · 鼠标光标自动隐藏延时】
 * 单位微秒，1000000us = 1 秒。全屏播放时若 1 秒内无鼠标活动，
 * 调用 SDL_ShowCursor(SDL_DISABLE) 隐藏光标；有活动则重新显示。
 * 使用处：read_thread/事件处理中配合 CURSOR_HIDE_DELAY 与 SDL_WarpMouseInWindow。
 * ========================================================================== */
#define CURSOR_HIDE_DELAY 1000000                                        /* 无操作 1 秒（1e6 微秒）后隐藏鼠标光标 */

/* ============================================================================
 * 【调参宏 · 字幕渲染策略开关】
 * 值为 1 时启用"一趟式"字幕渲染：直接以最终尺寸调用
 * avsubtitle_subtitle 的 blend 路径，省去"先按原始分辨率渲染再缩放"的
 * 两趟处理，性能更好；置 0 则保留旧的"先渲染后缩放"分支便于对比调试。
 * 使用处：subtitle 绘制/convert_sample_format 相关代码中的 #if 分支。
 * ========================================================================== */
#define USE_ONEPASS_SUBTITLE_RENDER 1                                    /* 启用字幕一趟式渲染（跳过二次缩放路径） */

/* ============================================================================
 * 【数据结构 · MyAVPacketList：单个数据包链表节点】
 * 问题背景：解码包队列里不仅要保存 AVPacket 本身，还要保存它所属的
 * "系列号 serial"。serial 是 ffplay 用来识别 flush/seek 的关键机制：
 * 每次 flush 会让 PacketQueue.serial 自增，队列里已有的旧包仍带旧 serial；
 * 下游（解码器、帧队列、时钟）比较 serial，即可判断"这个包/这帧已经过期，
 * 属于上一次播放位置，必须丢弃"，从而避免 seek 后画面/声音错乱。
 * 因此用本结构把 pkt 与其 serial 绑定。它被整体拷贝进 AVFifo 中存储。
 * 字段：pkt —— 指向 AVPacket（数据/pts/dts/流索引等），内存由队列拥有；
 *       serial —— 入队时 PacketQueue.serial 的快照值。
 * ========================================================================== */
typedef struct MyAVPacketList {
    AVPacket *pkt;                                                       /* 该节点承载的压缩数据包 */
    int serial;                                                          /* 入队时的队列系列号，用于识别 seek/flush 后的过期包 */
} MyAVPacketList;

/* ============================================================================
 * 【数据结构 · PacketQueue：线程安全的解码前包队列】
 * 这是 ffplay 生产者—消费者模型的中枢：
 *   生产者 = read_thread（SDL 线程，调用 av_read_frame 解复用）通过
 *            packet_queue_put 投放 AVPacket；
 *   消费者 = auddec/viddec/subdec 三个解码线程通过
 *            packet_queue_get 取包喂给 avcodec_send_packet。
 * "线程安全"体现在 mutex 保护全部状态、cond 让消费端在队列空时休眠
 * （而不是忙等），生产端放入包后 signal 唤醒消费者。
 * "有界"体现在 size 达到 MAX_QUEUE_SIZE（或 nb_packets/duration 超限）时
 * 生产端主动停止读包，实现反压。
 * 字段含义：
 *   pkt_list     —— AVFifo 泛型队列，元素为 MyAVPacketList；新版 ffmpeg 用
 *                   av_fifo_peek/read/write 代替了旧的 AVPacketList 手写链表。
 *   nb_packets   —— 当前队列内包个数（入队加一、出队减一）。
 *   size         —— 累计的包数据字节数（各 AVPacket.size 之和，
 *                   入队累加、出队递减），用于与 MAX_QUEUE_SIZE 比较。
 *   duration     —— 累计时长（以 AV_TIME_BASE 为单位的 int64），用于按"缓冲
 *                   了多少秒"来判断是否可以起播。
 *   abort_request—— 置 1 表示整个播放要退出：所有等待条件变量的地方都要
 *                   立即返回，避免线程挂死在 SDL_CondWait 上无法 join。
 *   serial       —— 当前系列号；packet_queue_flush 时递增，见上面说明。
 *   mutex        —— SDL 互斥锁，保护本结构所有字段。
 *   cond         —— 条件变量："队列非空/需要唤醒"通知，配合 mutex 使用。
 * 关于 flush（与旧版 ffplay 不同，务必注意）：本版本已经没有 flush_pkt 哨兵包。
 *       packet_queue_flush 只在锁内把 AVFifo 中的包逐个读出并 av_packet_free
 *       释放，然后把 nb_packets/size/duration 清零、serial 自增。
 *       因此队列里并不存在"待消费的 flush 标记"，只有已被解码线程取走、尚未
 *       处理完的包仍带旧 serial；packet_queue_get 会把所取包的 serial 通过出参
 *       回传，解码线程发现它与自己上一轮的 pkt_serial 不同，即判定发生过 flush，
 *       于是 avcodec_flush_buffers 并重置时间戳基线（见 Decoder 说明）。
 * ========================================================================== */
typedef struct PacketQueue {
    AVFifo *pkt_list;                                                    /* 存放 MyAVPacketList 的先进先出队列容器 */
    int nb_packets;                                                      /* 队列中包的个数 */
    int size;                                                            /* 队列中包数据的总字节数，与 MAX_QUEUE_SIZE 比较 */
    int64_t duration;                                                    /* 队列中包的累计时长（AV_TIME_BASE 单位） */
    int abort_request;                                                   /* 全局中止标志，置位后等待者立即退出 */
    int serial;                                                          /* 当前系列号，flush 时自增用于作废旧数据 */
    SDL_mutex *mutex;                                                    /* 保护本队列所有字段的互斥锁 */
    SDL_cond *cond;                                                      /* 队列非空/需要唤醒时通知消费者的条件变量 */
} PacketQueue;

/* ============================================================================
 * 【调参宏 · 帧队列（FrameQueue）容量】
 * 解码后的帧队列长度：视频 3、字幕 16、音频样本 9。
 * FRAME_QUEUE_SIZE 取三者最大值（=16），因为 Frame.queue[] 是固定长度数组，
 * 必须以最大需求分配；实际使用时由 max_size 字段限制各个队列真正可用的槽位数。
 * 视频只需 3 帧是因为 video_refresh 会立刻消费并显示；音频 9 帧用于抵消
 * SDL 回调取数的抖动；字幕 16 帧因为字幕帧停留时间长、需要预读更多。
 * ========================================================================== */
#define VIDEO_PICTURE_QUEUE_SIZE 3                                       /* 视频图像帧队列容量 */
#define SUBPICTURE_QUEUE_SIZE 16                                         /* 字幕帧队列容量 */
#define SAMPLE_QUEUE_SIZE 9                                              /* 音频样本帧队列容量 */
#define FRAME_QUEUE_SIZE FFMAX(SAMPLE_QUEUE_SIZE, FFMAX(VIDEO_PICTURE_QUEUE_SIZE, SUBPICTURE_QUEUE_SIZE)) /* 静态数组按最大容量分配（此处为 16） */

/* ============================================================================
 * 【数据结构 · AudioParams：一套音频格式描述】
 * 用来描述"某一段音频链路上的格式"，ffplay 中同时存在三份（见 VideoState 的
 * audio_src / audio_filter_src / audio_tgt）：解码原始格式、进入音频滤镜的
 * 格式、以及最终要求 SDL 声卡播放的格式。比较这三者即可决定需要建立哪些
 * swresample / 滤镜转换。
 * 字段：freq          —— 采样率（Hz），如 44100/48000。
 *       ch_layout     —— 新版声道布局对象（含数量与位置掩码），取代旧 int channel_layout。
 *       fmt           —— 采样格式（AVSampleFormat），目标一般为 AV_SAMPLE_FMT_S16 交错。
 *       frame_size    —— 每帧（一个采样点 × 所有声道）字节数 = 声道数 × 每样本字节数。
 *       bytes_per_sec —— 每秒字节数 = freq × frame_size，用于把"字节数"换算成
 *                        "秒"，audio_clock 推进与缓冲时长计算都靠它。
 * ========================================================================== */
typedef struct AudioParams {
    int freq;                                                            /* 采样率 Hz */
    AVChannelLayout ch_layout;                                           /* 声道布局（数量与声道位置） */
    enum AVSampleFormat fmt;                                             /* PCM 采样格式 */
    int frame_size;                                                      /* 单个采样帧（全声道）字节数 */
    int bytes_per_sec;                                                   /* 每秒字节数，用于时长换算 */
} AudioParams;

/* ============================================================================
 * 【数据结构 · Clock：播放时钟】
 * 为什么需要它：ffplay 必须回答"现在应该播放到哪个时间戳"，用它来
 * 决定视频帧是提前显示、等待还是丢弃。每个 VideoState 有三个 Clock 实例
 * （audclk / vidclk / extclk），主从同步方式由 av_sync_type 选择其一为基准。
 * 实现技巧：不直接依赖系统时钟单调推进，而是记录"某帧的 pts"与"当时拿到
 * 该 pts 的墙钟时间"之间的差值 pts_drift，之后用
 *     pts = pts_drift + 当前墙钟时间 * speed
 * 反推当前位置。这样 pause（不再更新）、seek（重新设 drift）、变速
 * （改 speed）都只需改动这几个数，无需定时器。
 * 字段：pts          —— 时钟基准值，即上次更新时对应的媒体时间戳（秒）。
 *       pts_drift    —— 基准 pts 与更新时刻墙钟的差，是"免定时器推进"的关键。
 *       last_updated —— 上次更新时钟时的 av_gettime_relative 值（秒）。
 *       speed        —— 播放倍速（1.0 正常；外部时钟用它做微调）。
 *       serial       —— 本时钟是基于哪个系列号的包建立的；若与队列 serial 不符，
 *                       说明发生过 seek，该时钟值已经作废。
 *       paused       —— 是否处于暂停：暂停时时钟不再推进（保持显示当前帧）。
 *       queue_serial —— 指向所属 PacketQueue 的 serial 字段的指针，用于
 *                       "过期时钟检测"：get_master_sync 等地方比较两者，
 *                       不一致就认为时钟无效并返回 NAN，促使重新对齐。
 * 主要使用方：clock_get / clock_set_pt / clock_queue_serial /
 *             audio_cb（音频时钟）、video_refresh（视频时钟）、
 *             以及外部时钟的 update_external_clock_speed。
 * ========================================================================== */
typedef struct Clock {
    double pts;           /* clock base */                               /* 时钟基准：上次更新时对应的媒体时间（秒） */
    double pts_drift;     /* clock base minus time at which we updated the clock */ /* 基准 pts 减去更新时刻墙钟，用于免定时器推进 */
    double last_updated;                                                   /* 上次更新时钟时的墙钟时间（秒） */
    double speed;                                                          /* 播放速度倍率，1.0 为正常速度 */
    int serial;           /* clock is based on a packet with this serial */ /* 本时钟所依据包的系列号，用于判断时钟是否已过期 */
    int paused;                                                            /* 暂停标志，置位时时钟停止推进 */
    int *queue_serial;    /* pointer to the current packet queue serial, used for obsolete clock detection */ /* 指向所属包队列 serial 的指针，用于检测时钟过期 */
} Clock;

/* ============================================================================
 * 【数据结构 · FrameData：附加在 AVFrame 上的私有 side data】
 * AVFrame 允许通过 av_frame_get_side_data / AV_FRAME_DATA_* 挂载私有数据。
 * ffplay 定义自己的 side data 类型（配合后面区间的 FrameData 附着函数），
 * 把"这一帧在输入文件中的字节位置 pkt_pos"随帧一起传递到渲染端，
 * 从而在显示时知道当前帧对应文件的哪个偏移（-stats / seek by bytes 功能）。
 * 之所以单独建结构而不直接用 AVFrame.pos：滤镜图会创建新帧，pos 容易丢失，
 * 而 side data 可以显式复制过去。
 * 字段：pkt_pos —— 产生该帧的数据包在输入流中的字节偏移（未知时为 -1）。
 * ========================================================================== */
typedef struct FrameData {
    int64_t pkt_pos;                                                     /* 该帧对应数据包在输入文件中的字节位置 */
} FrameData;

/* ============================================================================
 * 【数据结构 · Frame：统一封装"解码帧 + 渲染缓冲"】
 * 设计动机：视频图像、音频样本、字幕三种数据在 ffplay 中要走同样的
 * 队列管理流程（入队、等空闲槽、带 serial 作废），因此用同一个 Frame
 * 结构做封装，字段按需使用：视频用 frame/width/height/format，音频用
 * frame->extended_data 里的 PCM，字幕用 sub。
 * 注释原文即说明它是"处理所有已解码数据类型与已分配渲染缓冲的公共结构"。
 * 字段：frame    —— 持有解码（并经滤镜）后的 AVFrame；视频帧含像素数据，
 *                   音频帧含重采样后的 PCM 平面；字幕帧此处一般为空。
 *          sub   —— AVSubtitle 字幕对象（含位图 rects 或文本 ASS 事件）。
 *      serial    —— 该帧来自哪个系列号的包；frame_queue_peek 等消费者比对
 *                   serial 与队列 serial，实现 seek 后旧帧不显示。
 *          pts   —— 该帧的展示时间戳（秒，已从流时间基换算好）。
 *     duration   —— 该帧预计展示时长（秒），由 pts 差分或帧率推算，
 *                   决定 video_refresh 中下一次显示的时刻。
 *          pos   —— 对应包在文件中的字节偏移（用于字幕/统计信息）。
 *        width / height / format —— 视频宽高与像素格式（AVPixelFormat），
 *                   供 renderer 创建纹理与 sws 转换使用。
 *          sar   —— 采样宽高比（Sample Aspect Ratio），非方形像素时需要
 *                   据此计算真实显示尺寸。
 *      uploaded —— 渲染端标记：该帧的像素是否已经上传到 GPU 纹理；
 *                   避免同一帧每轮刷新都重复上传（1 表示已上传）。
 *        flip_v —— 是否需要垂直翻转（某些设备/采集源图像是倒的）。
 * ========================================================================== */
/* Common struct for handling all types of decoded data and allocated render buffers. */
typedef struct Frame {
    AVFrame *frame;                                                      /* 解码/滤镜后的 AVFrame（视频像素或音频 PCM） */
    AVSubtitle sub;                                                      /* 字幕帧内容（位图 rects 或文本事件） */
    int serial;                                                          /* 帧所属系列号，用于丢弃 seek 前的过期帧 */
    double pts;           /* presentation timestamp for the frame */     /* 帧展示时间戳（秒） */
    double duration;      /* estimated duration of the frame */          /* 帧预计显示时长（秒） */
    int64_t pos;          /* byte position of the frame in the input file */ /* 帧对应包在输入文件中的字节偏移 */
    int width;                                                           /* 图像宽度（像素） */
    int height;                                                          /* 图像高度（像素） */
    int format;                                                          /* 像素格式 AVPixelFormat */
    AVRational sar;                                                      /* 采样宽高比，用于还原真实显示比例 */
    int uploaded;                                                        /* 像素是否已上传至渲染纹理，避免重复上传 */
    int flip_v;                                                          /* 是否需要垂直翻转显示 */
} Frame;

/* ============================================================================
 * 【数据结构 · FrameQueue：固定容量环形帧队列】
 * 位于"解码线程"与"主循环/SDL 回调"之间，是第二级缓冲（第一级是 PacketQueue）。
 * 环形实现要点：queue[] 为固定数组，rindex（读位置）、windex（写位置）
 * 都通过 `% max_size` 取模回绕；size 记录当前有效元素数。
 * 关键技巧 rindex_shown（0 或 1）：frame_queue_peek(rindex + rindex_shown)
 * 得到"下一帧"，frame_queue_peek(rindex + 1 - rindex_shown) 得到"当前正显示的帧"。
 * 这让 video_refresh 能在"下一帧尚未解码出来"时继续用当前帧重绘（配合
 * frame_queue_dup_frame 复制上一帧），实现平滑补帧；rindex_shown 只在
 * frame_queue_next 时翻转，从而在不移动读指针的情况下区分"已显示/待显示"。
 * 同步：mutex 保护状态；cond 用于
 *   ① 生产端（解码线程）在队列满时等待空位；
 *   ② 消费端（视频刷新/音频回调）在队列空时等待新帧；
 *   ③ abort_request 置位时统一唤醒所有等待者以便退出。
 * keep_last：为 1（视频、字幕队列）时，frame_queue_next 不会真正丢弃最后一帧，
 *   而是重复返回它——保证窗口里始终有画面可显示，不会黑屏；音频队列置 0。
 * 字段：queue     —— 定长帧数组，长度 FRAME_QUEUE_SIZE。
 *       rindex    —— 读下标（下一次要消费的槽位）。
 *       windex    —— 写下标（下一次要写入的槽位）。
 *       size      —— 当前队列中的帧数（<= max_size）。
 *       max_size  —— 本队列实际允许的槽位数（视频 3 / 音频 9 / 字幕 16）。
*      keep_last  —— 是否在耗尽后保留最后一帧供重复显示。
 *       rindex_shown —— 0/1 标志，区分"当前显示帧"与"下一帧"，用于补帧。
 *       mutex/cond —— 环形队列的互斥锁与条件变量。
 *       pktq      —— 关联的包队列指针，帧队列空时可回查包队列是否已 EOF/
 *                    abort，从而判断"不会再有新帧了"。
 * ========================================================================== */
typedef struct FrameQueue {
    Frame queue[FRAME_QUEUE_SIZE];                                       /* 环形帧数组（固定容量 16） */
    int rindex;                                                          /* 读下标，指向下一个待消费槽位 */
    int windex;                                                          /* 写下标，指向下一个待写入槽位 */
    int size;                                                            /* 队列中当前有效帧数 */
    int max_size;                                                        /* 本队列实际可用槽位数 */
    int keep_last;                                                       /* 是否保留最后一帧供重复显示（视频/字幕为 1） */
    int rindex_shown;                                                    /* 0/1 标志，区分当前显示帧与下一帧 */
    SDL_mutex *mutex;                                                    /* 保护环形队列状态的互斥锁 */
    SDL_cond *cond;                                                      /* 满/空/中止时使用的条件变量 */
    PacketQueue *pktq;                                                   /* 关联的包队列，用于判断是否已无后续数据 */
} FrameQueue;

/* ============================================================================
 * 【枚举 · 音视频同步主从模式】
 * 对应命令行 -sync 参数（值 1/2/3）与 VideoState.av_sync_type。
 * AV_SYNC_AUDIO_MASTER（默认）：以音频时钟为准，视频主动追音频；
 *   人耳对声音断续远比对画面丢帧敏感，所以这是最自然的默认选择。
 * AV_SYNC_VIDEO_MASTER：以视频时钟为准，音频通过重采样增删样本去追视频
 *   （无视频流的纯音频播放时不适用）。
 * AV_SYNC_EXTERNAL_CLOCK：以独立的 extclk 为准，音频与视频都向它对齐，
 *   适合直播/采集等实时源（此时音频不能靠自身做主时钟）。
 * 本枚举没有名字标签（匿名 enum），常量直接进入全局命名空间。
 * ========================================================================== */
enum {
    AV_SYNC_AUDIO_MASTER, /* default choice */                           /* 音频为主时钟，视频对齐音频（默认） */
    AV_SYNC_VIDEO_MASTER,                                                /* 视频为主时钟，音频通过重采样对齐视频 */
    AV_SYNC_EXTERNAL_CLOCK, /* synchronize to an external clock */        /* 使用外部独立时钟，音视频都向它同步 */
};

/* ============================================================================
 * 【数据结构 · Decoder：单路流的解码器封装 + 独立解码线程】
 * 每一路启用的流（音频/视频/字幕）各有一个 Decoder 实例，各自跑一个
 * SDL 线程（音频/视频走 decoder_thread_func，字幕走 subtitle_thread，
 * 在 stream_component_open 里用 SDL_CreateThread 创建；decoder_init 本身
 * 只初始化结构，不接收线程函数指针）。
 * 它解决的核心问题：把"取包—送包—收帧—入帧队列"的循环封装成独立线程，
 * 并在 seek/flush 时安全地重置解码器状态。
 * flush / seek 机制（本版本实现）：解码循环持续比较 d->queue->serial 与
 *   d->pkt_serial（上次取到包的系列号）。两者相等说明包仍有效；不等说明期间
 *   发生过 packet_queue_flush（seek/切流/关停），解码线程便丢弃该包、调用
 *   avcodec_flush_buffers 清空解码器内部缓冲、把 finished 归零，并把
 *   next_pts/next_pts_tb 重置为 start_pts/start_pts_tb（seek 目标点），使输出
 *   帧的时间轴重新对齐。此后输出帧带新的 pkt_serial，帧队列与时钟据此把旧
 *   serial 的在途帧与旧时钟一并判为过期。
 * 字段：pkt             —— 复用的临时 AVPacket（av_packet_alloc 一次，反复
 *                         ref/unref），避免每包一次 malloc。
 *       queue           —— 输入包队列（audioq/videoq/subtitleq 之一）。
 *       avctx           —— 该流的 AVCodecContext（打开的解码器上下文）。
 *       pkt_serial      —— 上次从队列取出包的系列号快照（由 packet_queue_get
 *                         的出参回传），与 queue->serial 不等即表示发生过 flush，
 *                         手上这个包已作废需要丢弃。decoder_init 中初值为 -1。
 *       finished        —— 输入已 EOF 且解码器已排空（drain 完成），置位后
 *                         不再请求新数据。
 *       packet_pending  —— 已经从队列取出但尚未成功送给解码器的包（例如
 *                         avcodec_send_packet 返回 EAGAIN 时暂存），下轮重试。
 *       empty_queue_cond—— 包队列被取空（nb_packets == 0）时解码线程 signal 的
 *                         条件变量。decoder_init 传入的实参就是
 *                         is->continue_read_thread，即读包线程在"队列已满/暂停/
 *                         seek 中"时挂起等待的那把条件变量。于是形成反馈回路：
 *                         读线程把队列填满后挂起 → 解码线程消费空后 signal
 *                         → 唤醒读线程继续读包（生产者被消费者反向下发许可）。
 *       start_pts/start_pts_tb —— 该流已知的起始 pts 与时间基（decoder_init 中
 *                         置为 AV_NOPTS_VALUE，seek 成功后由读线程写入）；
 *                         flush 时用它重置 next_pts，把解码输出时间轴重新
 *                         对齐到 seek 目标点。
 *       next_pts/next_pts_tb   —— 已知的下一帧 pts 及时间基；解码器不回传
 *                         正确 pts（部分裸流/损坏流）时用它合成时间戳。
 *       decoder_tid     —— SDL 线程句柄，join 时用于回收线程资源。
 * ========================================================================== */
typedef struct Decoder {
    AVPacket *pkt;                                                       /* 复用的临时 AVPacket，减少反复分配 */
    PacketQueue *queue;                                                  /* 输入来源：该流的包队列 */
    AVCodecContext *avctx;                                               /* 该流的解码器上下文 */
    int pkt_serial;                                                      /* 上次取出包的系列号快照，与队列 serial 不等则该包作废 */
    int finished;                                                        /* 输入耗尽且解码器已排空的标志 */
    int packet_pending;                                                  /* 有包待重发（send_packet 返回 EAGAIN） */
    SDL_cond *empty_queue_cond;                                          /* 队列取空时 signal 的条件变量（实为唤醒读线程） */
    int64_t start_pts;                                                   /* 该流已知的起始 pts，flush 后用于重置时间轴 */
    AVRational start_pts_tb;                                             /* start_pts 的时间基 */
    int64_t next_pts;                                                    /* 已知的下一帧 pts，用于缺时间戳时合成 */
    AVRational next_pts_tb;                                              /* next_pts 的时间基 */
    SDL_Thread *decoder_tid;                                             /* 解码线程句柄 */
} Decoder;

/* ============================================================================
 * 【数据结构 · VideoState：一次播放会话的总状态（ffplay 的"根对象"）】
 * 整个 ffplay 只创建一个 VideoState（全局 is），所有全局逻辑都围绕它展开：
 * 主函数 stream_open 分配并初始化它，read_thread 与三个 decoder 线程共享它，
 * 事件循环通过它读写暂停/seek/音量等状态，退出时由 stream_close 统一释放。
 * 之所以把所有东西塞进一个大结构，是为了避免几十个全局变量带来的线程可见性
 * 与生命周期管理混乱：集中一处，便于统一加锁与统一销毁。
 * ---------------------------------------------------------------------------
 * ▸ 读线程与生命周期控制：
 *   read_tid          —— 读包（解复用）线程句柄，进程内唯一的 av_read_frame 循环。
 *   iformat           —— 用户通过 -f 强制指定的输入格式（NULL 表示自动探测）。
 *   abort_request     —— 全局退出标志：置 1 后所有线程的条件等待都会退出，
 *                        主循环停止向渲染器提交帧，是关停流程的第一环。
 *   force_refresh     —— 要求 video_refresh 无条件重绘当前画面（窗口被遮挡、
 *                        缩放、seek、切换显示模式等场景）。
 *   paused / last_paused —— 当前/上一轮的暂停状态，用于检测"刚刚恢复播放"
 *                        从而重建时钟、恢复 SDL 音频。
 *   queue_attachments_req —— 要求把 attach 流（封面图、内嵌字体等）的附件
 *                        数据一次性取出的请求标志。
 *   seek_req / seek_flags / seek_pos / seek_rel —— 主循环置位的 seek 请求及其
 *                        参数（绝对位置/相对字节偏移/AVSEEK_FLAG 标志），
 *                        read_thread 检测到后执行真正的 avformat_seek_file 并 flush 各队列。
 *   read_pause_return —— 读线程因暂停而返回时的原因值（区分 EOF 与暂停退出）。
 *   ic                —— AVFormatContext，解复用器实例，持有 streams 数组。
 *   realtime          —— 是否为实时源（无 duration、或 -rt 指定、或采集设备）；
 *                        影响同步策略（改用外部时钟、不做 seek 缓冲等）。
 * ▸ 三个时钟：audclk（音频）、vidclk（视频）、extclk（外部），见 Clock 说明。
 * ▸ 三个帧队列：pictq（视频图像）、subpq（字幕）、sampq（音频样本）。
 * ▸ 三个解码器：auddec、viddec、subdec（各自独立线程，见 Decoder 说明）。
 * ▸ audio_stream / av_sync_type —— 选中音频流的索引（-1 表示无音频或已关闭）、
 *   本会话实际采用的同步模式（取自上面的匿名 enum）。
 * ▸ 音频同步平滑滤波器：audio_diff_cum（累计偏差）、audio_diff_avg_coef
 *   （由 AUDIO_DIFF_AVG_NB 算出的一阶滤波系数）、audio_diff_threshold
 *   （收敛判定阈值）、audio_diff_avg_count（已参与平均的次数）。
 *   audio_clock / audio_clock_serial —— 当前已送入声卡的播放位置（秒）及其系列号。
 *   audio_st —— 音频 AVStream 指针（时间基、元数据来源）。
 *   audioq —— 音频包队列。
 * ▸ SDL 音频缓冲链路（audio_cb 每次回调从这里搬数据给声卡）：
 *   audio_hw_buf_size       —— SDL 实际分配的硬件缓冲大小（可能大于请求值）。
 *   audio_buf / audio_buf_size     —— 供给回调读取的 PCM 缓冲及其字节数。
 *   audio_buf1 / audio_buf1_size   —— 解码+重采样后帧的原始暂存缓冲（swr 的输出目标）。
 *   audio_buf_index         —— 下一次回调从 audio_buf 的哪个字节偏移开始拷贝。
 *   audio_write_buf_size    —— 为消除回调取数间隙（gap）而补的静音字节数。
 *   audio_volume / muted    —— 音量（256 = 0dB 原始音量）与静音标志。
 *   audio_src / audio_filter_src / audio_tgt —— 三段链路的 AudioParams：
 *                        解码输出格式、滤镜输入格式、SDL 目标格式。
 *   swr_ctx —— 重采样上下文（把 audio_filter_src 转成 audio_tgt，并可做样本数补偿）。
 *   frame_drops_early / frame_drops_late —— 统计计数：因队列满而提前丢帧、
 *                        因迟到（落后于时钟）而丢帧的次数，退出时打印。
 * ▸ 可视化（-windowpopup/-showmode）：
 *   show_mode —— 显示模式枚举（见下方内联 enum ShowMode 各值）。
 *   sample_array / sample_array_index / last_i_start —— 绘制波形/频谱用的
 *                        环形 PCM 缓存、写入位置、本次绘制的起始下标。
 *   rdft / rdft_fn / rdft_bits / real_data / rdft_data —— libavutil tx 的 RDFT
 *                        上下文、执行函数、点数以 2 为底的幂次、输入实数数组、
 *                        复数输出数组（供 draw spectrum 用）。
 *   xpos / last_vis_time —— 频谱滚动绘制的横坐标位置与上次绘制时间。
 *   render_params —— 传给渲染后端的参数（窗口大小、缩放、滤镜名等，见 RenderParams）。
 *   vis_texture / sub_texture / vid_texture —— 三种 SDL 纹理：可视化图层、
 *                        字幕图层、视频图层，分层叠加绘制。
 * ▸ 字幕：subtitle_stream（选中字幕流索引）、subtitle_st（流指针）、
 *   subtitleq（字幕包队列）。
 * ▸ 视频节拍与滤镜：
 *   frame_timer / frame_last_returned_time / frame_last_filter_delay —— 视频
 *                        帧率估计与滤镜延迟补偿所需的计时量。
 *   video_stream / video_st / videoq —— 视频流索引、流对象与包队列。
 *   max_frame_duration —— 帧时长上限；超过则认为时间戳跳变（非正常长帧）。
 *   sub_convert_ctx —— 字幕位图转 RGBA 用的 SwsContext（可复用，避免重复创建）。
 *   eof —— 读到文件尾的标志，驱动 EOF 后的收尾与退出逻辑。
 *   filename / width,height,xleft,ytop / step —— 输入文件名、窗口客户区尺寸与
 *                        位置、单帧步进模式标志（按帧前进时置位）。
 *   vfilter_idx —— 用户指定视频滤镜链中当前启用的那条的索引（-1 表示不过滤镜）。
 *   in/out_video_filter、in/out_audio_filter —— 两条滤镜链的首尾节点
 *                        （buffersrc 与 buffersink），加帧与取帧的入口出口。
 *   agraph —— 音频滤镜图（单独一张图，便于按音量等参数动态重建）。
 *   last_video_stream / last_audio_stream / last_subtitle_stream —— 上一次使用
 *                        的流索引；切换流（按 v/a/s 键）时据此关闭旧解码器。
 *   continue_read_thread —— read_thread 主等待条件变量：暂停、seek、队列满
 *                        等场景都在此等待，其他线程通过 signal 唤醒它。
 * ---------------------------------------------------------------------------
 * 结构体内出现的空行是原代码为上述分组留的视觉分隔，保持原样。
 * ========================================================================== */
typedef struct VideoState {
    SDL_Thread *read_tid;                                                /* 读包（解复用）线程句柄 */
    const AVInputFormat *iformat;                                        /* 用户强制指定的输入格式，NULL 为自动探测 */
    int abort_request;                                                   /* 全局中止标志，驱动所有线程退出 */
    int force_refresh;                                                   /* 要求无条件重绘当前画面 */
    int paused;                                                          /* 当前暂停状态 */
    int last_paused;                                                     /* 上一轮暂停状态，用于检测恢复播放 */
    int queue_attachments_req;                                           /* 请求取出附件（封面/字体）数据 */
    int seek_req;                                                        /* seek 请求标志，由读线程消费 */
    int seek_flags;                                                      /* seek 使用的 AVSEEK_FLAG 标志 */
    int64_t seek_pos;                                                    /* 绝对 seek 目标位置 */
    int64_t seek_rel;                                                    /* 相对 seek 偏移（按字节 seek 时使用） */
    int read_pause_return;                                               /* 读线程因暂停返回时的原因值 */
    AVFormatContext *ic;                                                 /* 解复用器上下文，持有各 AVStream */
    int realtime;                                                        /* 是否为实时源（影响同步策略） */

    Clock audclk;                                                        /* 音频播放时钟 */
    Clock vidclk;                                                        /* 视频播放时钟 */
    Clock extclk;                                                        /* 外部播放时钟 */

    FrameQueue pictq;                                                    /* 解码后视频图像帧队列 */
    FrameQueue subpq;                                                    /* 解码后字幕帧队列 */
    FrameQueue sampq;                                                    /* 解码后音频样本帧队列 */

    Decoder auddec;                                                      /* 音频解码器封装（独立线程） */
    Decoder viddec;                                                      /* 视频解码器封装（独立线程） */
    Decoder subdec;                                                      /* 字幕解码器封装（独立线程） */

    int audio_stream;                                                    /* 选中音频流索引，-1 表示无/已关闭 */

    int av_sync_type;                                                    /* 本会话采用的同步模式（enum 三值之一） */

    double audio_clock;                                                  /* 音频已播放到的时间位置（秒） */
    int audio_clock_serial;                                              /* 音频时钟所属系列号 */
    double audio_diff_cum; /* used for AV difference average computation */ /* 音视频偏差滑动平均的累计值 */
    double audio_diff_avg_coef;                                          /* 一阶滑动平均滤波系数（由 AUDIO_DIFF_AVG_NB 算出） */
    double audio_diff_threshold;                                         /* 偏差平均后触发处理的阈值 */
    int audio_diff_avg_count;                                            /* 已参与平均计算的次数 */
    AVStream *audio_st;                                                  /* 音频 AVStream 指针 */
    PacketQueue audioq;                                                  /* 音频压缩数据包队列 */
    int audio_hw_buf_size;                                               /* SDL 实际分配的音频缓冲大小 */
    uint8_t *audio_buf;                                                  /* 供 SDL 回调读取的 PCM 缓冲 */
    uint8_t *audio_buf1;                                                 /* 解码/重采样结果的原始暂存缓冲 */
    unsigned int audio_buf_size; /* in bytes */                          /* audio_buf 的有效字节数 */
    unsigned int audio_buf1_size;                                        /* audio_buf1 的容量/有效字节数 */
    int audio_buf_index; /* in bytes */                                  /* 下次回调读取 audio_buf 的字节偏移 */
    int audio_write_buf_size;                                            /* 为补齐间隙而写入的静音字节数 */
    int audio_volume;                                                    /* 音量，256 代表 0dB 原始音量 */
    int muted;                                                           /* 静音标志 */
    struct AudioParams audio_src;                                        /* 解码输出的音频格式 */
    struct AudioParams audio_filter_src;                                 /* 音频滤镜输入侧的格式 */
    struct AudioParams audio_tgt;                                        /* 交给 SDL 播放的目标格式 */
    struct SwrContext *swr_ctx;                                          /* 重采样上下文（含同步样本补偿） */
    int frame_drops_early;                                               /* 因队列满提前丢帧的计数 */
    int frame_drops_late;                                                /* 因落后于时钟丢帧的计数 */

    /* 内联枚举 ShowMode：窗口内容显示模式，对应 -showmode 参数
     * SHOW_MODE_NONE = -1 不显示任何内容（仅声音）
     * SHOW_MODE_VIDEO = 0 正常显示视频画面（默认）
     * SHOW_MODE_WAVES     用 sample_array 绘制音频波形
     * SHOW_MODE_RDFT      用 rdft 变换结果绘制频谱图
     * SHOW_MODE_NB        枚举项个数，用于合法性校验（不是有效模式） */
    enum ShowMode {
        SHOW_MODE_NONE = -1, SHOW_MODE_VIDEO = 0, SHOW_MODE_WAVES, SHOW_MODE_RDFT, SHOW_MODE_NB /* NB 为模式总数，仅用于边界校验 */
    } show_mode;                                                         /* 当前窗口显示模式 */
    int16_t sample_array[SAMPLE_ARRAY_SIZE];                             /* 波形/频谱可视化的 PCM 样本环形缓存 */
    int sample_array_index;                                              /* 写入 sample_array 的当前位置 */
    int last_i_start;                                                    /* 上一次绘制的起始下标（RDFT 输入起点） */
    AVTXContext *rdft;                                                   /* libavutil tx 的 RDFT 变换上下文 */
    av_tx_fn rdft_fn;                                                    /* RDFT 执行函数指针 */
    int rdft_bits;                                                       /* RDFT 点数 = 1 << rdft_bits */
    float *real_data;                                                    /* RDFT 输入实数数组 */
    AVComplexFloat *rdft_data;                                           /* RDFT 输出复数数组（幅度谱来源） */
    int xpos;                                                            /* 频谱图滚动绘制的横坐标 */
    double last_vis_time;                                                /* 上次执行可视化的时间戳 */
    RenderParams render_params;                                          /* 传给渲染后端的参数集合 */
    SDL_Texture *vis_texture;                                            /* 可视化图层纹理 */
    SDL_Texture *sub_texture;                                            /* 字幕图层纹理 */
    SDL_Texture *vid_texture;                                            /* 视频图层纹理 */

    int subtitle_stream;                                                 /* 选中字幕流索引 */
    AVStream *subtitle_st;                                               /* 字幕 AVStream 指针 */
    PacketQueue subtitleq;                                               /* 字幕压缩数据包队列 */

    double frame_timer;                                                  /* 帧率估计用的计时器 */
    double frame_last_returned_time;                                     /* 上次向渲染器提交帧的时间 */
    double frame_last_filter_delay;                                      /* 上次滤镜引入的延迟补偿量 */
    int video_stream;                                                    /* 选中视频流索引 */
    AVStream *video_st;                                                  /* 视频 AVStream 指针 */
    PacketQueue videoq;                                                  /* 视频压缩数据包队列 */
    /* 下一行原注释（//）说明：单帧时长上限，超过则认为时间戳不连续（跳变） */
    double max_frame_duration;      // maximum duration of a frame - above this, we consider the jump a timestamp discontinuity
    struct SwsContext *sub_convert_ctx;                                  /* 字幕位图转 RGBA 用的可复用缩放上下文 */
    int eof;                                                             /* 已读到输入末尾的标志 */

    char *filename;                                                      /* 输入文件 URL/路径的副本 */
    int width, height, xleft, ytop;                                      /* 视频显示区宽高与窗口内左上角位置 */
    int step;                                                            /* 单帧步进模式标志（逐帧前进） */

    int vfilter_idx;                                                     /* 当前启用的视频滤镜链索引 */
    /* 以下 5 行原代码自带 // 注释，说明滤镜链首尾节点与音频滤镜图；
     * 由于 // 会吞掉同一行后续内容，此处改为在上方块注释中说明：
     * in_video_filter/out_video_filter 是视频链的第一个/最后一个滤镜；
     * in_audio_filter/out_audio_filter 是音频链的第一个/最后一个滤镜；
     * agraph 是单独维护的音频滤镜图。 */
    AVFilterContext *in_video_filter;   // the first filter in the video chain
    AVFilterContext *out_video_filter;  // the last filter in the video chain
    AVFilterContext *in_audio_filter;   // the first filter in the audio chain
    AVFilterContext *out_audio_filter;  // the last filter in the audio chain
    AVFilterGraph *agraph;              // audio filter graph

    int last_video_stream, last_audio_stream, last_subtitle_stream;      /* 上次使用的流索引，切流时用于关闭旧解码器 */

    SDL_cond *continue_read_thread;                                      /* 读线程的主等待条件（暂停/seek/队列满时在此挂起） */
} VideoState;

/* 下面进入"用户可通过命令行指定的选项"全局变量声明区（属于下一分段） */
/* options specified by the user */
/*
 * ============================================================================
 * 【全局配置变量区总览】源文件第 307 行至第 356 行
 * ----------------------------------------------------------------------------
 * 作用：这一段是本播放器（ffplay）全部的"命令行可调"全局静态变量，构成
 *       整份源码中唯一的一份"用户意图"存储。ffmpeg 的选项解析框架
 *       （fftools/cmdutils.c 中的 OptionDef 表，本文件后半部分的 options[]）
 *       通过 { &变量 } 取地址的方式，在 parse_options() 阶段直接把命令行
 *       参数写入这些变量；此后播放流程（stream_open / decode / video_open /
 *       read_thread / event_loop 等）在各处直接读取它们，不再逐层传参。
 * 解决什么问题：
 *   1) 避免为几十个开关设计冗长的参数传递链（ffplay 是单文件示例程序，
 *      使用文件作用域静态变量换取代码简洁）。
 *   2) 集中定义"默认行为"：这里的初始化值就是不带任何命令行参数时
 *      ffplay 的行为基线（例如 640x480 窗口、音量 100%、音频主时钟）。
 * 语义约定：
 *   - 未显式初始化者为 0（C 语言静态存储期零初始化），即"关闭"。
 *   - 取值 -1 者表示"未设置/自动判断"，稍后在 stream_open() 中依据容器
 *     格式能力或输入类型改写为 0 或 1（例如 seek_by_bytes、framedrop、
 *     infinite_buffer、decoder_reorder_pts）。
 *   - 生命周期：这些变量在 main() 之前完成初始化，在 do_exit() 中对少量
 *     字符串成员做 av_freep 释放；除少数运行期被改写（如 screen_width、
 *     default_width、is_full_screen、cursor_*）外，解析完成后基本只读，
 *     因此多线程读取无需加锁。
 * 与播放流程的关系：本区变量决定了"打开哪个输入、选哪些流、用什么同步
 *   策略、窗口多大、要不要显示、要不要丢帧、缓冲区上限、用哪个渲染后端"，
 *   是理解后续所有函数行为的入口。
 * ============================================================================
 */
static const AVInputFormat *file_iformat;                                /* 强制使用的解复用器（输入容器格式），由 -f 经 opt_format() 用 av_find_input_format() 查表得到；非空时传给 avformat_open_input() 跳过探测 */
static const char *input_filename;                                       /* 要播放的输入（文件名或 URL），由位置参数经 opt_input_file() 用 av_strdup 保存；video_open() 在 window_title 为空时把它当窗口标题 */
static const char *window_title;                                         /* 窗口标题，对应 -window_title；未指定时 stream_open() 会用元数据 title 或输入文件名填充 */
static int default_width  = 640;                                         /* 窗口默认宽度，对应 -x（opt_width）；未指定时为 640，并在 determine_display_parameters() 中按视频宽高比/SAR 重算为合适的 rect.w */
static int default_height = 480;                                         /* 窗口默认高度，对应 -y（opt_height）；未指定时为 480，同样会被 determine_display_parameters() 按内容尺寸改写 */
static int screen_width  = 0;                                            /* 强制窗口宽度，0 表示"不强制、跟随视频内容"；video_open() 中 screen_width ? screen_width : default_width 决定最终尺寸，窗口 resize 事件也会改写它 */
static int screen_height = 0;                                            /* 强制窗口高度，语义同上；窗口大小改变事件中与 screen_width 一起记录新尺寸，并用于 vk_renderer_resize() */
static int screen_left = SDL_WINDOWPOS_CENTERED;                         /* 窗口左上角 x 坐标，对应 -left；默认取 SDL 的"居中"哨兵值，由 SDL_SetWindowPosition() 解释 */
static int screen_top = SDL_WINDOWPOS_CENTERED;                          /* 窗口上边界 y 坐标，对应 -top；默认同为 SDL 居中哨兵值 */
static int audio_disable;                                                /* 关闭音频播放，对应 -an；为真时 SDL 不初始化音频子系统，stream_component_open() 不为音频流创建解码线程 */
static int video_disable;                                                /* 关闭视频解码与显示，对应 -vn；-nodisp 时（main 中）会被强制置 1 */
static int subtitle_disable;                                             /* 关闭字幕流选择，对应 -sn；为真时不查找字幕流，字幕队列与字幕解码线程都不会创建 */
static const char* wanted_stream_spec[AVMEDIA_TYPE_NB] = {0};            /* 按流 specifier 精确选流（如 "0:a:1"），分别对应 -ast/-vst/-sst；在流枚举循环中交给 avformat_match_stream_specifier() 匹配，命中即锁定该类型流 */
static int seek_by_bytes = -1;                                           /* 是否按字节定位，对应 -bytes（0 关 1 开 -1 自动）；-1 时在 stream_open() 里依据容器是否有 AVFMT_NO_BYTE_SEEK、AVFMT_TS_DISCONT 且非 ogg 自动决定；影响左右键与鼠标点击 seek 的走法 */
static float seek_interval = 10;                                         /* 左右方向键单次跳转秒数，对应 -seek_interval；为 0 时事件循环回退到硬编码的 10 秒 */
static int display_disable;                                              /* 关闭图形显示，对应 -nodisp；为真时不创建窗口/渲染器，并顺带禁掉视频（main 中），此时仍走音频时钟同步路径 */
static int borderless;                                                   /* 无边框窗口，对应 -noborder；创建窗口时置 SDL_WINDOW_BORDERLESS，否则置 SDL_WINDOW_RESIZABLE */
static int alwaysontop;                                                  /* 窗口置顶，对应 -alwaysontop；置 SDL_WINDOW_ALWAYS_ON_TOP（需 SDL 2.0.5 以上，否则仅告警） */
static int startup_volume = 100;                                         /* 起始音量百分比（0~100），对应 -volume；stream_open() 中裁剪后按 SDL_MIX_MAXVOLUME 比例换算成 is 的音频音量 */
static int show_status = -1;                                             /* 是否在 stderr 打印状态行/流信息，对应 -stats；这里 -1 为真值，因此默认会显示，被显式关闭时才是 0；读线程与显示循环据此刷新进度行 */
static int av_sync_type = AV_SYNC_AUDIO_MASTER;                          /* 主时钟选择（audio/video/ext），对应 -sync（opt_sync）；决定以谁的时间戳为准做 A/V 同步，ext 时还会按缓冲水位动态调整外部时钟速度 */
static int64_t start_time = AV_NOPTS_VALUE;                              /* 起始播放位置（微秒），对应 -ss；AV_NOPTS_VALUE 表示从开头播放；打开流后叠加容器 start_time 再做一次 seek，循环播放时也以它为回跳起点 */
static int64_t duration = AV_NOPTS_VALUE;                                /* 只播放的时长（微秒），对应 -t；读线程用它把落在播放区间外的数据包过滤掉，不做入队 */
static int fast = 0;                                                     /* 允许非规范兼容的快速优化，对应 -fast；为真时给解码上下设置快速解码相关标志，牺牲部分精确性换取速度 */
static int genpts = 0;                                                   /* 是否生成缺失的 PTS，对应 -genpts；为真时给 AVFormatContext 置 AVFMT_FLAG_GENPTS，由 demuxer 补造时间戳 */
static int lowres = 0;                                                   /* 解码端低分辨率降采样档位，对应 -lowres；创建解码上下文时与 codec 的 max_lowres 取小后写入 avctx->lowres（并作为私有选项下发） */
static int decoder_reorder_pts = -1;                                     /* PTS 取自何处，对应 -drp（0 关 1 开 -1 自动）；-1 时解码线程用 best_effort_timestamp，0 时用 pkt_dts，1 时保留解码器给出的 pts */
static int autoexit;                                                     /* 播放结束（或出错）即退出，对应 -autoexit；否则播放到文件尾后进程驻留在事件循环等待用户按键 */
static int exit_on_keydown;                                              /* 任意按键即退出，对应 -exitonkeydown；否则仅 ESC/q 退出，其余按键走功能分发 */
static int exit_on_mousedown;                                            /* 任意鼠标按下即退出，对应 -exitonmousedown；否则鼠标点击用于按比例 seek */
static int loop = 1;                                                     /* 循环播放次数，对应 -loop；0 与负数语义在读线程的播放结束分支里判定：loop==1 表示不重播，其余值每结束一次递减并回到 start_time */
static int framedrop = -1;                                               /* CPU 跟不上时是否丢帧，对应 -framedrop（-1 自动）；自动模式下"只要主时钟不是视频时钟"就允许丢帧，用于维持同步不追帧 */
static int infinite_buffer = -1;                                         /* 是否不限输入缓冲，对应 -infbuf（-1 自动）；stream_open 中若检测到实时源（rtp/rtsp/sdp/rawvideo 等）则置 1，从而跳过读线程的队列水位反压 */
static enum ShowMode show_mode = SHOW_MODE_NONE;                         /* 显示模式（video/waves/rdft），对应 -showmode（opt_show_mode）；NONE 表示未定，打开流后按是否存在视频流自动选 VIDEO 或 RDFT */
static const char *audio_codec_name;                                     /* 强制音频解码器名，对应 -acodec（也可由 -codec a:名称 经 opt_codec 写入）；流打开时用 avcodec_find_decoder_by_name 查表覆盖默认解码器 */
static const char *subtitle_codec_name;                                  /* 强制字幕解码器名，对应 -scodec，同上（-codec s:名称） */
static const char *video_codec_name;                                     /* 强制视频解码器名，对应 -vcodec，同上（-codec v:名称） */
double rdftspeed = 0.02;                                                 /* 频谱（RDFT）波形刷新的最小间隔秒数，对应 -rdftspeed（毫秒单位写入 double）；注意本行无 static，是文件外可见的全局符号；用于限制音频可视化重绘频率并回推剩余等待时间 */
static int64_t cursor_last_shown;                                        /* 上一次让鼠标光标可见的时间戳（微秒）；与 CURSOR_HIDE_DELAY 一起实现"播放中无操作自动隐藏光标，有鼠标动作再显示" */
static int cursor_hidden = 0;                                            /* 当前光标是否已隐藏的标志；事件循环检测到鼠标移动时若为真则调用 SDL_ShowCursor 并复位 */
static const char **vfilters_list = NULL;                                /* 视频滤镜串数组，每项来自一次 -vf（opt_add_vfilter 逐个 av_strdup 追加）；配置视频滤镜图时按 is->vfilter_idx 取一条，w 键用于在多条之间轮换 */
static int nb_vfilters = 0;                                              /* vfilters_list 中已登记的条目数量（即数组长度）；GROW_ARRAY 每次递增，越界检查与释放循环都以它为准 */
static char *afilters = NULL;                                            /* 音频滤镜串，对应 -af；配置音频滤镜图时传入，重建音频目标参数时也会复用 */
static int autorotate = 1;                                               /* 是否按显示旋转元数据自动旋转画面，对应 -autorotate（默认开）；为真时在流打开处读取 side data 并写入渲染参数 */
static int find_stream_info = 1;                                         /* 是否调用 avformat_find_stream_info() 探测缺失的编码参数，对应 -find_stream_info（默认开）；关闭可加快打开但可能导致缺少分辨率/采样率等信息 */
static int filter_nbthreads = 0;                                         /* 每个滤镜图允许的工作线程数，对应 -filter_threads；0 表示由 libavfilter 自行决定，会写入滤镜图的 nb_threads */
static int enable_vulkan = 0;                                            /* 使用 Vulkan 渲染后端，对应 -enable_vulkan；为真（或仅指定 -hwaccel 时自动打开）则创建 vk_renderer 而非 SDL_Renderer，窗口加 SDL_WINDOW_VULKAN 标志 */
static char *vulkan_params = NULL;                                       /* Vulkan 后端参数串（key=value 用冒号分隔），对应 -vulkan_params；用 av_dict_parse_string 解析后交给 vk_renderer_create() */
static char *video_background = NULL;                                    /* 透明视频的背景设置串，对应 -video_bg；解析后进入渲染参数，绘制时先铺背景色/背景类型再画帧 */
static const char *hwaccel = NULL;                                       /* 硬件加速解码类型名（如 cuda/videotoolbox），对应 -hwaccel；create_hwaccel() 用它查 AVHWDeviceType 并建立 hw_device_ctx，同时会联动打开 Vulkan 显示 */

/*
 * ============================================================================
 * 【运行期全局状态】源文件第 358 行至第 362 行
 * ----------------------------------------------------------------------------
 * 与上一段"用户配置"不同，这里是程序自己维护的运行时状态：由用户交互或
 * 音频回调写入，被其他线程读取。它们变化频繁但不参与命令行解析。
 *  - is_full_screen：全屏开关。初值来自 -fs（OPT_TYPE_BOOL 绑定），运行中
 *    按 f 键或左键双击时由 toggle_fullscreen() 取反并立即调用
 *    SDL_SetWindowFullscreen()，因此它是"配置项 + 运行期可变状态"的混合体。
 *  - audio_callback_time：SDL 音频回调进入时记录的单调时钟（微秒）。
 *    它是音频主时钟的"真实锚点"：音频回调把"已送入硬件的量"折算成时间后
 *    用 set_clock_at() 更新 audclk，折算就依赖本变量；随后显示/同步代码
 *    用它估算"距离上次回调过了多久"，从而对音频时钟做实时外推，避免用
 *    一次过期值做同步。写者：音频回调线程；读者：视频显示与同步线程。
 *  - FF_QUIT_EVENT：自定义 SDL 事件号，取 SDL_USEREVENT+2，用于把"退出
 *    播放器"从任意工作线程（读线程结束、解码线程出错）投递回唯一处理
 *    事件的 SDL 主线程；事件循环收到后 do_exit()。SDL 事件必须在主线程
 *    经 SDL_PushEvent/SDL_WaitEvent 通道流转，不能跨线程直接调 SDL API。
 * ============================================================================
 */
/* current context */
static int is_full_screen;                                               /* 当前是否处于全屏；-fs 赋初值，f 键/双击取反并立即生效 */
static int64_t audio_callback_time;                                      /* 最近一次 SDL 音频回调的时刻（微秒），用于音频时钟外推与硬件缓冲水位估算 */

#define FF_QUIT_EVENT    (SDL_USEREVENT + 2)                             /* 自定义退出事件号，供工作线程经 SDL 事件队列通知主线程收尾退出 */

/*
 * ============================================================================
 * 【SDL 显示与音频子系统全局对象】源文件第 364 行至第 369 行
 * ----------------------------------------------------------------------------
 * 作用：整个程序只存在一个窗口/一个渲染器/一个打开的音频设备，故直接以
 *       文件作用域静态句柄保存，供 video_open、video_display、
 *       音频回调、事件循环以及退出清理各处共享。
 *  - window：SDL 主窗口句柄。main() 中按 borderless/alwaysontop/enable_vulkan
 *    组装 flags 后 SDL_CreateWindow 得到；失败即 do_exit。标题、尺寸、
 *    位置、全屏切换都通过它下发。
 *  - renderer：SDL 软件/硬件加速 2D 渲染器（非 Vulkan 路径）。优先带
 *    ACCELERATED|PRESENTVSYNC 创建，失败回退为纯软件；所有 SDL_UpdateWindowSurface
 *    风格的绘制（SDL_RenderCopy/纹理）都落在它上面，Vulkan 路径下保持 NULL。
 *  - renderer_info：SDL_GetRendererInfo 的结果缓存，含渲染器名与其支持的
 *    纹理格式列表。关键用途是视频解码器像素格式协商：把本表
 *    sdl_texture_format_map 与 renderer_info.texture_formats 做交集，
 *    生成候选 pix_fmts 交给解码器，避免协商出渲染器画不出来的格式。
 *  - audio_dev：SDL_OpenDevice 返回的音频设备标识。后续 SDL_PauseAudioDevice、
 *    SDL_GetAudioDeviceStatus、关闭设备都靠它；0 表示未成功打开。
 *  - vk_renderer：Vulkan 渲染器实例指针（ffplay_renderer.h 提供的不透明类型）。
 *    为 NULL 表示走 SDL 渲染路径；非 NULL 时帧上屏改为 vk_renderer_display()，
 *    并可向解码器提供 Vulkan 硬件设备（vk_renderer_get_hw_dev）。
 * 线程约束：这些句柄只在主线程创建与销毁，其他线程仅通过 SDL 事件间接影响。
 * ============================================================================
 */
static SDL_Window *window;                                               /* 唯一的主窗口句柄，标题/尺寸/位置/全屏与上屏都通过它 */
static SDL_Renderer *renderer;                                           /* SDL 2D 渲染器句柄（非 Vulkan 路径使用），Vulkan 启用时保持为空 */
static SDL_RendererInfo renderer_info = {0};                             /* 渲染器能力缓存，主要用于取支持纹理格式列表以协商解码器输出像素格式 */
static SDL_AudioDeviceID audio_dev;                                      /* 已打开的 SDL 音频设备 ID，暂停/查询状态/关闭均需要它 */

static VkRenderer *vk_renderer;                                          /* Vulkan 渲染器实例，NULL 表示未启用 Vulkan 而走 SDL 渲染 */

/*
 * ============================================================================
 * 【像素格式到 SDL 纹理格式的映射表】源文件第 371 行至第 394 行
 * ----------------------------------------------------------------------------
 * 解决什么问题：libavcodec 用 AVPixelFormat 描述像素布局，SDL 用
 *   SDL_PIXELFORMAT_* 描述纹理布局，两套枚举无共同编号；播放器必须在
 *   "解码器能输出"与"渲染器能画"之间做一次翻译与交集运算。
 * 结构：使用"结构体字面量 + 内联匿名 struct 标签"定义条目类型
 *   TextureFormatEntry（AV 侧格式 + SDL 侧格式），并静态初始化整表。
 *   表尾无哨兵，遍历统一用 FF_ARRAY_ELEMS(sdl_texture_format_map)。
 * 两处消费者：
 *   1) 上屏前（get_sdl_pix_fmt 类逻辑）：线性查表把 AVPixelFormat 换成
 *      SDL_PIXELFORMAT_*，用于创建/复用纹理；查不到即"不支持的像素格式"。
 *   2) 解码器初始化：反向二重循环，把渲染器支持的每个纹理格式在表中
 *      找到对应 AVPixelFormat，收集成 pix_fmts[] 作为解码器的
 *      get_format/像素格式候选列表，从而一次性完成能力协商。
 * 说明：RGB32/RGB32_1 等条目区分大小端字节序，_NE() 宏用于按目标字节序
 *   选择 RGB0/0BGR 这类"含未用通道"的布局，与 SDL 的 RGBX8888 等对应；
 *   同时收录 IYUV/YUY2/UYVY 等 YUV 打包/平面格式，覆盖常见解码输出。
 * ============================================================================
 */
static const struct TextureFormatEntry {                                 /* 定义一条映射：AV 侧像素格式与 SDL 侧纹理格式成对出现 */
    enum AVPixelFormat format;                                           /* libavcodec 侧的像素格式（AV_PIX_FMT_*） */
    int texture_fmt;                                                     /* SDL 侧的纹理像素格式（SDL_PIXELFORMAT_*），用 int 以匹配 SDL API 形参类型 */
} sdl_texture_format_map[] = {                                           /* 静态映射表本体，条目数由 FF_ARRAY_ELEMS 在遍历处求得 */
    { AV_PIX_FMT_RGB8,           SDL_PIXELFORMAT_RGB332 },              /* 8 位 RGB(3:3:2) 打包 */
    { AV_PIX_FMT_RGB444,         SDL_PIXELFORMAT_RGB444 },              /* 16 位 RGB(4:4:4) */
    { AV_PIX_FMT_RGB555,         SDL_PIXELFORMAT_RGB555 },              /* 15 位 RGB(5:5:5)，高位保留 */
    { AV_PIX_FMT_BGR555,         SDL_PIXELFORMAT_BGR555 },              /* BGR 字节序变体，与上条字节排列相反 */
    { AV_PIX_FMT_RGB565,         SDL_PIXELFORMAT_RGB565 },              /* 16 位 RGB(5:6:5)，绿色多 1 位 */
    { AV_PIX_FMT_BGR565,         SDL_PIXELFORMAT_BGR565 },              /* BGR 字节序变体 */
    { AV_PIX_FMT_RGB24,          SDL_PIXELFORMAT_RGB24 },               /* 24 位无填充 RGB 三字节打包 */
    { AV_PIX_FMT_BGR24,          SDL_PIXELFORMAT_BGR24 },               /* 24 位无填充 BGR */
    { AV_PIX_FMT_0RGB32,         SDL_PIXELFORMAT_RGB888 },              /* 32 位含高字节未用的 RGB（本机字节序 0RGB） */
    { AV_PIX_FMT_0BGR32,         SDL_PIXELFORMAT_BGR888 },              /* 32 位含高字节未用的 BGR */
    { AV_PIX_FMT_NE(RGB0, 0BGR), SDL_PIXELFORMAT_RGBX8888 },            /* 未用通道在低位一侧，用 NE 宏按大小端择一 */
    { AV_PIX_FMT_NE(BGR0, 0RGB), SDL_PIXELFORMAT_BGRX8888 },            /* 同上，BGR 版本 */
    { AV_PIX_FMT_RGB32,          SDL_PIXELFORMAT_ARGB8888 },            /* 本机 32 位 RGB，等价 ARGB8888 布局 */
    { AV_PIX_FMT_RGB32_1,        SDL_PIXELFORMAT_RGBA8888 },            /* 通道次序旋转一档的 32 位 RGB */
    { AV_PIX_FMT_BGR32,          SDL_PIXELFORMAT_ABGR8888 },            /* 本机 32 位 BGR */
    { AV_PIX_FMT_BGR32_1,        SDL_PIXELFORMAT_BGRA8888 },            /* 通道次序旋转一档的 32 位 BGR */
    { AV_PIX_FMT_YUV420P,        SDL_PIXELFORMAT_IYUV },                /* 最常见解码输出：YUV420 平面（I420 次序） */
    { AV_PIX_FMT_YUYV422,        SDL_PIXELFORMAT_YUY2 },                /* YUV422 打包 YUYV 四字符码纹理 */
    { AV_PIX_FMT_UYVY422,        SDL_PIXELFORMAT_UYVY },                /* YUV422 打包 UYVY 四字符码纹理 */
};                                                                       /* 表结束（无哨兵条目，遍历依赖数组长度宏） */

/*
 * ============================================================================
 * 【opt_add_vfilter】源文件第 396 行至第 407 行
 * ----------------------------------------------------------------------------
 * 作用：-vf 选项的处理函数（OPT_TYPE_FUNC | OPT_FUNC_ARG 形式，签名为
 *       cmdutils 约定的 (optctx, opt, arg)），把一条视频滤镜描述串追加到
 *       vfilters_list 尾部，同时维护计数 nb_vfilters。
 * 解决什么问题：允许用户重复给多个 -vf（例如 -vf negate -vf hflip），
 *   播放器把每一条视为"一套可切换的滤镜配置"，运行期按 w 键在
 *   is->vfilter_idx 上轮转，从而不重启就能切换滤镜组合。
 * 参数：optctx 未使用（cmdutils 通用签名）；opt 为选项名（未使用）；
 *       arg 为用户给出的滤镜图描述串。
 * 返回：0 成功；负值为错误码——GROW_ARRAY 扩容失败透传其错误码，
 *       av_strdup 返回空则返回 AVERROR(ENOMEM)。
 * 关键语义：
 *   - GROW_ARRAY(vfilters_list, nb_vfilters) 是宏，先把指针指向的数组
 *     （可为 NULL）扩容一个元素并把 nb_vfilters 自增，因此写入位置是
 *     nb_vfilters-1（新追加槽位）。
 *   - 用 av_strdup 复制字符串而不是保存 argv 指针：argv 的生命周期虽在
 *     main 内有效，但统一由播放器持有并在 do_exit() 中逐项 av_freep，
 *     释放路径明确、与 -codec 之类的字符串选项一致。
 * 被谁调用：cmdutils 的选项解析循环（parse_options → parse_optgroup），
 *       即只在启动阶段执行；解析结果在流打开配置视频滤镜图时被读取
 *       （vfilters_list[is->vfilter_idx]）。
 * ============================================================================
 */
static int opt_add_vfilter(void *optctx, const char *opt, const char *arg) /* -vf 处理函数：追加一条视频滤镜配置；optctx/opt 未用，arg 为滤镜串 */
{
    int ret = GROW_ARRAY(vfilters_list, nb_vfilters);                    /* 数组扩容一个元素，nb_vfilters 同步加一；失败返回负值错误码 */
    if (ret < 0)                                                         /* 扩容失败（内存不足）时不再写入，直接向上返回错误 */
        return ret;                                                      /* 透传 GROW_ARRAY 的错误码给选项解析层，最终导致启动失败 */

    vfilters_list[nb_vfilters - 1] = av_strdup(arg);                     /* 把滤镜串复制到堆上，存入刚新增的最后一个槽位 */
    if (!vfilters_list[nb_vfilters - 1])                                 /* 复制失败（返回空指针）说明内存不足 */
        return AVERROR(ENOMEM);                                          /* 返回 ENOMEM；注意已扩容的空槽位保持 NULL，释放循环可安全处理 */

    return 0;                                                            /* 成功：该条 -vf 已登记，等待流打开时按需启用 */
}

/*
 * ============================================================================
 * 【cmp_audio_fmts】源文件第 409 行至第 418 行
 * ----------------------------------------------------------------------------
 * 作用：比较"解码/重采样得到的音频格式"与"声卡目标音频格式"是否等价，
 *       返回 0 表示等价（无需重采样/重新初始化音频设备），非 0 表示不等价。
 * 解决什么问题：SDL 只接受一种固定的设备格式，而解码输出可能是 planar 或
 *   packed、不同采样深度、不同声道数。每次音频参数变化时都要判断"是否
 *   真的变了"，否则频繁重建重采样上下文与音频设备会带来爆音与开销。
 * 参数：fmt1/channel_count1 为一侧的采样格式与声道数，fmt2/channel_count2
 *       为另一侧。
 * 返回：不等价返回真（非 0），等价返回 0（语义是"不同"，不是"小于"）。
 * 单声道特例的原因：单声道下 AV_SAMPLE_FMT_S16 与 AV_SAMPLE_FMT_S16P
 *   在内存中的字节序列完全相同（每帧一个采样），平面与交错的差别只在多
 *   声道时才成立；因此先各自 av_get_packed_sample_fmt() 归一化到交错形式
 *   再比较，避免为单声道做无谓的重采样。
 * 多声道情形：声道数不同必然不等价；声道数相同则要求采样格式严格相同
 *   （此时 planar 与 packed 布局不同，必须重采样）。
 * 被谁调用：音频解码/重采样路径中判断是否重建 SwrContext 与音频设备
 *   （audio_open / 重采样参数比对处）。
 * 声明为 static inline：只在文件内使用且极短，供编译器内联到调用点。
 * ============================================================================
 */
static inline
int cmp_audio_fmts(enum AVSampleFormat fmt1, int64_t channel_count1,   /* 第一侧采样格式与声道数 */
                   enum AVSampleFormat fmt2, int64_t channel_count2)   /* 第二侧采样格式与声道数；返回非 0 代表两种格式不等价 */
{
    /* If channel count == 1, planar and non-planar formats are the same */
    if (channel_count1 == 1 && channel_count2 == 1)                     /* 两侧都是单声道：平面与交错布局的内存内容一致，只需比较归一化后的采样格式 */
        return av_get_packed_sample_fmt(fmt1) != av_get_packed_sample_fmt(fmt2); /* 归一化到交错格式后比较，不同则返回真 */
    else
        return channel_count1 != channel_count2 || fmt1 != fmt2;        /* 一般情形：声道数不同，或采样格式不同，都判为不等价 */
}

/*
 * ============================================================================
 * 【PacketQueue：数据包队列（生产者/消费者缓冲）总述】源文件第 420 行至第 566 行
 * ----------------------------------------------------------------------------
 * 数据结构（定义见文件前部 PacketQueue / MyAVPacketList）：
 *   - pkt_list：AVFifo，元素为 MyAVPacketList（{ AVPacket *pkt; int serial; }）。
 *   - nb_packets / size / duration：入队时累加、出队时递减的统计量。size
 *     含包体字节数加一个节点结构开销，用于给读线程做"字节水位"反压；
 *     duration 累加包的 duration，用于按"秒数水位"判断是否已缓冲足够。
 *   - abort_request：中止标志，置 1 后所有阻塞点立即退出，用于关停与出错。
 *   - serial：队列"世代号"（代际序列），只在 flush 与 start 时自增。
 *   - mutex / cond：保护以上全部字段，并作为空队列等待/唤醒信道。
 *
 * 三个线程角色：
 *   生产者 = 读线程 read_thread（av_read_frame 出包后 packet_queue_put 入队，
 *            按 stream_index 分发到 audioq / videoq / subtitleq 三个队列）；
 *   消费者 = 三个解码线程（decoder_decode_frame 用 packet_queue_get(block=1)
 *            阻塞取包）；
 *   控制者 = SDL 主线程（seek / 切换流 / 退出时调用 flush、abort）与
 *            读线程自身（start、flush、结束时的空包投递）。
 *
 * serial 机制讲透（本播放器最关键的"过期数据淘汰"手段）：
 *   每个包入队时被打上"入队那一刻的 serial"快照（packet_queue_put_private），
 *   取出时把该快照回给消费者（packet_queue_get 的 serial 出参）。消费者把
 *   它连同解码出的帧一路带到 Frame 与 Clock（Frame.serial、Clock.serial）。
 *   当用户 seek 时，三个队列各执行一次 packet_queue_flush()，serial 自增；
 *   于是：
 *     1) 队列中残留的旧世代包被丢弃；但已经取出、正在解码或已在帧队列中的
 *        旧包/旧帧仍可能被短暂显示，靠比较 serial 识别并忽略（帧队列会跳过
 *        serial 与当前队列 serial 不一致的帧，时钟同理用 queue_serial 判过期）。
 *     2) 解码线程发现 packet_queue_get 返回的 pkt_serial 与自己上一帧的
 *        old_serial 不同，就知道"换世代了"，随即 avcodec_flush_buffers()
 *        清空解码器内部缓冲、复位 finished 与 next_pts，从新位置干净地重建
 *        时间轴。
 *     3) 取包后还会检查 d->queue->serial == d->pkt_serial：不相等说明这个包
 *        属于已被 flush 的旧世代，直接 unref 丢弃并继续取下一个，绝不解码。
 *   因此 serial 让"seek"可以无锁地让所有在途数据自我作废，而不必等待各阶段
 *   排空；它同时把 EOF 标记（finished = pkt_serial）与 EOF 之后的空包
 *   （put_nullpacket 投递的无数据包）归入正确世代，避免旧 EOF 结束新播放段。
 *
 * 反压（backpressure）讲透：
 *   本文件不使用 pipelined / no_flush 这类变量（可在整份源码中确认不存在），
 *   等价机制由读线程的三条判据实现：
 *     - 字节水位：三队列 size 之和超过 MAX_QUEUE_SIZE（15MB）即暂停读取；
 *     - 帧数水位：每条流都满足 stream_has_enough_packets（包数超过
 *       MIN_FRAMES=25 且队列内时长超过 1 秒；无该流、已 abort、或封面图流
 *       直接算"够"）也暂停读取；
 *     - 无限缓冲：infinite_buffer 为 1 时（显式 -infbuf，或自动判定为实时流）
 *       跳过以上两条，宁可无限增长也不能停，因为实时源（rtp/rtsp/sdp）
 *       停下读会丢网络数据、破坏直播。
 *   暂停方式是等待条件变量 continue_read_thread 至多 10ms 后重试；而解码
 *   线程在发现 queue->nb_packets == 0 时 SDL_CondSignal(empty_queue_cond)
 *   （绑定的正是同一个条件变量）来"主动叫醒"读线程，形成"消费者饿死即
 *   立刻继续生产"的闭环，避免固定的 10ms 轮询造成卡顿或空等。
 *   注意：队列本身不设容量上限（AV_FIFO_FLAG_AUTO_GROW 自动增长），反压
 *   完全靠"读线程自愿等待"而非阻塞 put；所以 packet_queue_put 永不阻塞，
 *   这也保证了 abort 时生产者能立刻退出。
 *
 * 锁语义：所有对队列字段的读写都在 q->mutex 内完成；_private 变体约定
 *   "调用方已持锁"，公开变体负责加解锁。cond 必须与该 mutex 配对使用，
 *   SDL_CondWait 原子地释放锁并挂起、被唤醒后再持锁返回，因此唤醒后
 *   重新检查条件（for(;;) 循环的必要性，防伪造唤醒与竞态）。
 * ============================================================================
 */

/*
 * packet_queue_put_private —— 入队的内部实现（调用方必须已持有 q->mutex）
 * 作用：把一个已经分配好的 AVPacket 节点写入 FIFO，并更新统计量、唤醒
 *       可能因空队列而阻塞的消费者。
 * 与 packet_queue_put 的分工：_private 不做内存分配、不加锁，只做"入队+记账"，
 *       以便公开函数把"可能失败的分配"放在锁外完成（缩短临界区，避免在
 *       持锁状态下调用较慢的分配器，也避免把分配失败与队列状态耦合）。
 * 参数：q 目标队列；pkt 生命周期已转交给队列的包（其缓冲区将由消费方
 *       av_packet_move_ref 取走，或在出错/flush 时 av_packet_free 释放）。
 * 返回：0 成功；-1 表示队列已请求中止（abort_request 置位，此时包未入队，
 *       由调用方负责释放，避免包泄漏在即将销毁的队列里）；
 *       其他负值为 av_fifo_write 的错误码（通常是 ENOMEM）。
 * serial 语义：pkt1.serial = q->serial 是"世代快照"的关键一行——包被记录为
 *       入队时刻所属的世代，之后 flush 自增 serial 也不会改变它，消费方
 *       由此辨别这个包是否已过期（详见本段总述）。
 * 被谁调用：packet_queue_put（唯一调用者）。
 */
static int packet_queue_put_private(PacketQueue *q, AVPacket *pkt)      /* 已持锁前提下的入队实现：写 FIFO、累加统计、唤醒等待者 */
{
    MyAVPacketList pkt1;                                                 /* 栈上临时节点（包指针 + 世代号），按值写入 FIFO 以避免再为节点分配内存 */
    int ret;                                                             /* av_fifo_write 的返回值暂存 */

    if (q->abort_request)                                                /* 队列已中止（关停/出错/正在销毁）则拒绝入队，防止向即将释放的队列塞包 */
       return -1;                                                        /* 返回 -1 表示"未入队"，调用方负责 av_packet_free 释放该包，避免泄漏 */


    pkt1.pkt = pkt;                                                      /* 记录包指针（所有权随之移交给队列） */
    pkt1.serial = q->serial;                                             /* 打上当前的世代号快照，供消费方在 flush/seek 之后识别并丢弃过期包 */

    ret = av_fifo_write(q->pkt_list, &pkt1, 1);                          /* 把节点拷贝进自动增长的 FIFO；容量不足时内部自动 realloc */
    if (ret < 0)                                                         /* 写入失败（一般为内存不足），节点未入队 */
        return ret;                                                      /* 透传负值错误码给上层，由其释放包并向上报告 */
    q->nb_packets++;                                                     /* 包计数加一：读线程据此判断"缓冲已足够"从而暂停读取 */
    q->size += pkt1.pkt->size + sizeof(pkt1);                            /* 字节水位累加：包体大小加上节点本身开销，供 15MB 上限反压判据使用 */
    q->duration += pkt1.pkt->duration;                                   /* 时长水位累加（以流 time_base 计），供"队列内时长超 1 秒即暂停读取"判据使用 */
    /* XXX: should duplicate packet data in DV case */
    SDL_CondSignal(q->cond);                                             /* 唤醒一个正在空队列上等包的消费者（阻塞式 packet_queue_get），保证取包立刻返回 */
    return 0;                                                            /* 入队成功 */
}

/*
 * packet_queue_put —— 入队的公开接口（内部完成加锁）
 * 作用：把调用者手里的包"移交给"队列，是读线程唯一的入队入口。
 * 为什么先分配再上锁：av_packet_alloc 可能失败；把分配放在锁外，锁内只做
 *   必要的队列操作，临界区最短。若分配失败，则丢弃调用者的包内容
 *   （av_packet_unref）并返回 -1，语义与"队列中止导致丢包"一致——
 *   读线程据此继续下一帧，不会把队列处于不一致状态。
 * 所有权语义：av_packet_move_ref(pkt1, pkt) 是"搬运"而非"复制"，成功后
 *   调用方的 pkt 变为空白包（不再持有缓冲区），因此读线程可以复用同一个
 *   AVPacket 变量反复调用 av_read_frame，零额外拷贝。
 * 失败回收：若 _private 返回负值（中止或 FIFO 写入失败），包已经不属于队列，
 *   这里 av_packet_free(&pkt1) 释放刚分配的节点与其缓冲区，避免泄漏。
 * 返回：0 成功；负值失败（-1 中止/分配失败，或 av_fifo 错误码）。
 * 调用者：read_thread（正常数据入队、封面图入队）、packet_queue_put_nullpacket。
 * 注意：本函数永不因队列满而阻塞（队列自动增长），反压在 read_thread 侧
 *   通过"暂停读取"实现，因此关停流程不会被生产者卡住。
 */
static int packet_queue_put(PacketQueue *q, AVPacket *pkt)              /* 公开入队：锁外分配、锁内入队，所有权经 move_ref 移交队列 */
{
    AVPacket *pkt1;                                                      /* 队列实际持有的新包对象（与调用者的 pkt 分离） */
    int ret;                                                             /* 入队结果 */

    pkt1 = av_packet_alloc();                                            /* 锁外分配包对象，缩短临界区并便于处理分配失败 */
    if (!pkt1) {                                                         /* 分配失败 */
        av_packet_unref(pkt);                                            /* 丢弃调用者包内的缓冲区引用，避免引用计数泄漏 */
        return -1;                                                       /* 以 -1 通知读线程本次入队失败（丢包） */
    }
    av_packet_move_ref(pkt1, pkt);                                       /* 把包内容搬进新对象：零拷贝，调用方的 pkt 随之后被复用 */

    SDL_LockMutex(q->mutex);                                             /* 进入临界区，保护 nb_packets/size/duration/serial 与 FIFO */
    ret = packet_queue_put_private(q, pkt1);                             /* 在持锁前提下执行真正的入队与统计更新 */
    SDL_UnlockMutex(q->mutex);                                           /* 离开临界区，允许消费者取包 */

    if (ret < 0)                                                         /* 入队失败：包的所有权仍在本地 */
        av_packet_free(&pkt1);                                           /* 释放未入队的包对象与缓冲区，杜绝内存泄漏 */

    return ret;                                                          /* 返回入队结果给读线程 */
}

/*
 * packet_queue_put_nullpacket —— 投递"EOF/空包"标记
 * 作用：构造一个没有数据（pkt->data == NULL、size == 0）但带 stream_index 的
 *       包并入队。它是"这条流的数据到此为止"的信令。
 * 解决什么问题：av_read_frame 返回 EOF 后不会再产生包，但解码线程仍阻塞在
 *       packet_queue_get 上等数据。投递空包让消费者拿到"无数据的包"，
 *       据此把解码器推入排空（drain）模式并最终置 finished，画面/声音
 *       自然收尾；同时该空包携带正确 serial，因此不会跨 seek 误结束新段。
 * 使用场景：
 *   1) 读线程遇到 AVERROR_EOF/avio_feof 时，向视频、音频、字幕三个队列各投
 *      一个（每个用自己的 stream_index 以便消费者分辨归属）；
 *   2) 内嵌封面图流程：先投递真实数据包，再投一个空包作为结束标记。
 * 参数：q 目标队列；pkt 由调用者提供的临时包（此处只设置 stream_index）；
 *       stream_index 该空包归属的流号。
 * 返回：透传 packet_queue_put 的结果。
 */
static int packet_queue_put_nullpacket(PacketQueue *q, AVPacket *pkt, int stream_index) /* 投递无数据的结束标记包，并标明它属于哪条流 */
{
    pkt->stream_index = stream_index;                                    /* 仅设置流号：消费者靠它区分 EOF 属于音频/视频/字幕哪一路 */
    return packet_queue_put(q, pkt);                                     /* 复用公开入队接口（空包同样被打上当前 serial 并被统计为 0 字节） */
}

/* packet queue handling */
/*
 * packet_queue_init —— 队列构造
 * 作用：初始化一个 PacketQueue，分配 FIFO、创建互斥锁与条件变量。
 * 何时调用：stream_open() 中依次初始化 audioq、videoq、subtitleq 三个队列
 *       （在创建读线程与解码线程之前），保证线程启动时同步原语已就绪。
 * 关键设计——abort_request 初始为 1：这是"默认关"的安全做法。构造完成后
 *       队列处于不可用状态，必须显式调用 packet_queue_start() 才允许收发；
 *       这样即便某线程过早调用 put/get，也会立即得到失败而不是在错误的
 *       状态下等待，消除"线程启动顺序"带来的竞态。
 * 参数：q 待初始化的队列（通常是 VideoState 内嵌成员地址）。
 * 返回：0 成功；AVERROR(ENOMEM) 表示 FIFO/锁/条件变量任一分配失败
 *       （失败时用 AV_LOG_FATAL 打印 SDL_GetError 便于诊断）。
 * 注意：memset 清零使 nb_packets/size/duration/serial 从 0 起步，serial 从 0
 *       开始计数，与 Clock.serial/Frame.serial 的初始 -1（"未知世代"）可区分。
 * FIFO 用 AV_FIFO_FLAG_AUTO_GROW：容量自动增长，因此 put 不阻塞（见总述）。
 */
static int packet_queue_init(PacketQueue *q)                             /* 构造队列：建 FIFO + 互斥锁 + 条件变量，并默认置为"未启动" */
{
    memset(q, 0, sizeof(PacketQueue));                                   /* 全部计数字段与 serial 归零，保证记账从一致状态开始 */
    q->pkt_list = av_fifo_alloc2(1, sizeof(MyAVPacketList), AV_FIFO_FLAG_AUTO_GROW); /* 建立自动增长的元素 FIFO，初始容量 1 个节点 */
    if (!q->pkt_list)                                                    /* FIFO 分配失败 */
        return AVERROR(ENOMEM);                                          /* 直接返回，调用方放弃打开该流 */
    q->mutex = SDL_CreateMutex();                                        /* 创建保护队列所有状态字段的互斥锁 */
    if (!q->mutex) {                                                     /* 锁创建失败 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateMutex(): %s\n", SDL_GetError()); /* 打印 SDL 错误详情（含换行的格式化日志行，故不加行尾说明） */
        return AVERROR(ENOMEM);                                          /* 统一以内存不足上报 */
    }
    q->cond = SDL_CreateCond();                                          /* 创建"队列非空"通知条件变量，供阻塞取包与唤醒配对使用 */
    if (!q->cond) {                                                      /* 条件变量创建失败 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError()); /* 打印 SDL 错误详情 */
        return AVERROR(ENOMEM);                                          /* 上报失败；此处不销毁已建的锁，交由整体退出路径回收（示例程序的简化） */
    }
    q->abort_request = 1;                                                /* 关键：初始视为已中止，须由 packet_queue_start 显式放开，避免线程过早使用队列 */
    return 0;                                                            /* 构造完成，等待 start */
}

/*
 * packet_queue_flush —— 清空队列并"翻世代"
 * 作用：丢弃队列中所有未消费的包，把统计量归零，并把 serial 自增。
 * 何时调用：
 *   1) stream_seek()/seek 流程：跳转后旧位置的包必须全部作废，否则解码器
 *      会继续输出跳转点之前的画面与声音（读线程在 seek 成功后对三条流
 *      各 flush 一次）；
 *   2) packet_queue_destroy() 复用它做资源回收。
 * serial++ 的作用（本函数的精髓）：
 *   - 队列里的旧包被物理释放，不再存在；
 *   - 但"已经离开队列"的数据仍散布在解码器内部缓冲、帧队列 Frame.serial、
 *     时钟 Clock.serial 中。它们各自记录的旧 serial 从此不再等于
 *     queue->serial，于是：帧队列拒绝显示它们、时钟通过 queue_serial 指针
 *     把自己标记为过期并停止参与同步、解码线程发现 pkt_serial 与
 *     queue->serial 不符就把包 unref 丢弃并 avcodec_flush_buffers() 重置
 *     解码器与 next_pts 时间轴。
 *   - 因此"一次自增"就完成了跨所有阶段的过期广播，无需任何线程等待或
 *     额外的跨模块信号，这正是 ffplay 用极小代价实现即时 seek 的关键。
 * 并发：全程持锁，确保"清空 + 归零 + 自增"对外是原子的——不会出现消费者
 *   读到"包已清空但 serial 还是旧值"的中间态。
 * 注意：不唤醒 cond。flush 只减少数据，阻塞中的消费者本就在等"有数据"，
 *   唤醒没有意义；真正需要打断等待的是 packet_queue_abort()。
 * 参数：q 目标队列；无返回值。
 */
static void packet_queue_flush(PacketQueue *q)                           /* 清空队列并把世代号自增，用于 seek 后废弃所有在途数据 */
{
    MyAVPacketList pkt1;                                                 /* 逐个读出旧节点用的临时变量 */

    SDL_LockMutex(q->mutex);                                             /* 持锁执行，保证"清空+归零+serial++"原子可见 */
    while (av_fifo_read(q->pkt_list, &pkt1, 1) >= 0)                     /* 只要还能读出节点就一直排空（读到空返回负值退出循环） */
        av_packet_free(&pkt1.pkt);                                       /* 释放该节点的包对象及其缓冲区引用，防止 seek 造成的内存堆积 */
    q->nb_packets = 0;                                                   /* 包计数归零，解除读线程的水位压力 */
    q->size = 0;                                                         /* 字节水位归零 */
    q->duration = 0;                                                     /* 时长水位归零 */
    q->serial++;                                                        /* 世代号自增：所有旧世代数据（含解码器与帧队列中者）即刻被判过期 */
    SDL_UnlockMutex(q->mutex);                                           /* 释放锁 */
}

/*
 * packet_queue_destroy —— 队列析构
 * 作用：先 flush 排空并释放所有残留包，再释放 FIFO、互斥锁与条件变量。
 * 何时调用：stream_close()/流打开失败的清理路径，在解码线程与读线程已经
 *       被 abort 并 join 之后调用（确保没有线程仍在锁上等待，否则销毁
 *       mutex/cond 属未定义行为）。
 * 复用 flush 的理由：flush 已实现"带锁排空 + 释放节点"，析构只需在其之上
 *       追加释放同步原语与 FIFO 容器，避免重复代码与两处逻辑不一致。
 * 参数：q；无返回值。注意执行后 q 内指针成为悬垂值，须由 init 重新赋值。
 */
static void packet_queue_destroy(PacketQueue *q)                         /* 析构队列：排空残留包并释放 FIFO、锁与条件变量 */
{
    packet_queue_flush(q);                                               /* 复用排空逻辑，释放队列内所有残留包对象 */
    av_fifo_freep2(&q->pkt_list);                                        /* 释放 FIFO 容器本身并把指针置空 */
    SDL_DestroyMutex(q->mutex);                                          /* 销毁互斥锁（调用前提：无线程仍在等待） */
    SDL_DestroyCond(q->cond);                                            /* 销毁条件变量 */
}

/*
 * packet_queue_abort —— 请求中止并打断阻塞者
 * 作用：置 abort_request = 1，并立即 signal 条件变量，唤醒所有正在
 *       packet_queue_get 中空等的消费者，使其从 SDL_CondWait 返回后
 *       在循环顶部看到 abort_request 而返回 -1，从而让各线程退出。
 * 解决什么问题：关窗/Ctrl+C/出错时，读线程不再产生包，解码线程会永久阻塞
 *       在条件变量上。若只设标志而不唤醒，就形成"标志已置但没人再看"的死锁。
 *       与 packet_queue_init 中"初始 abort=1"配对，构成整套关停协议。
 * 与 flush 的区别：flush 丢弃数据但不打断等待（数据减少无需唤醒）；
 *       abort 不改 serial、不释放包，只改变"是否允许继续工作"的状态。
 * 调用者：stream_close() 与 do_exit()/退出流程（先对三个队列 abort，再
 *       通过 decode_interrupt_cb 让阻塞在 av_read_frame 的读线程尽快返回，
 *       最后 join 线程并 destroy 队列）。
 * 并发：持锁修改标志再 signal，避免"检查标志—进入等待"窗口内的丢唤醒竞态。
 * 参数：q；无返回值。
 */
static void packet_queue_abort(PacketQueue *q)                           /* 置中止标志并唤醒所有阻塞取包者，驱动各线程收尾退出 */
{
    SDL_LockMutex(q->mutex);                                             /* 持锁修改状态，消除丢唤醒的竞态窗口 */

    q->abort_request = 1;                                                /* 标记队列不再接受 put，并让 get 返回 -1 */

    SDL_CondSignal(q->cond);                                             /* 唤醒一个等待中的消费者；被打断后它会看到 abort_request 而退出 */

    SDL_UnlockMutex(q->mutex);                                           /* 释放锁 */
}

/*
 * packet_queue_start —— 启动队列（解除初始的 abort 状态）
 * 作用：把 abort_request 清 0 并自增 serial，正式允许收发包。
 * 何时调用：stream_open() 中三条流的队列都 init 完成、解码器与解码线程
 *       准备就绪、读线程即将启动之前；以及循环重播等"重新开始播放"的场景
 *       中作为"进入新世代"的手段。
 * 为什么这里也要 serial++：abort 期间可能仍残留上一轮播放遗留的包，或
 *       帧队列/时钟还持有旧世代的时间戳。自增后，这些历史数据在消费者侧
 *       一律判为过期并被丢弃，新一轮播放不会与上一轮混叠（表现为重播时
 *       不闪回旧画面、时钟不从旧位置外推）。
 * 并发：持锁修改两个字段，保证二者对消费者原子生效。
 * 参数：q；无返回值。
 */
static void packet_queue_start(PacketQueue *q)                           /* 解除 abort 并开启新世代，正式开放收发 */
{
    SDL_LockMutex(q->mutex);                                             /* 持锁保证 abort 标志与 serial 同时可见 */
    q->abort_request = 0;                                                /* 关闭中止：put 可入队、get 可正常阻塞等待 */
    q->serial++;                                                        /* 开启新世代，丢弃上一轮播放遗留数据的"身份证" */
    SDL_UnlockMutex(q->mutex);                                           /* 释放锁 */
}

/* return < 0 if aborted, 0 if no packet and > 0 if packet.  */
/*
 * packet_queue_get —— 取包（阻塞/唤醒与世代交接的核心）
 * 作用：从队列取出最老的包交给调用者，并通过 serial 出参回传该包所属世代。
 * 返回值语义（务必与函数上方原注释一致）：
 *   < 0（固定 -1）：队列已中止，调用方（解码线程）应立即返回 -1 结束自身；
 *    = 0：本次没有包（仅在 block == 0 的非阻塞调用下可能出现）；
 *   > 0（固定 1）：成功取到一个包，pkt 中已被 move_ref 填入内容。
 * 参数：q 目标队列；pkt 输出（调用方持有的空包，成功后归调用者所有，用完
 *       需 av_packet_unref）；block 是否等待（解码线程传 1 阻塞取包；
 *       帧步进/探测类路径可传 0 做非阻塞尝试）；serial 可选出参，非 NULL
 *       时收到该包的世代快照（解码线程用它判断是否需要 flush 解码器）。
 * 阻塞与唤醒的完整机制（讲透）：
 *   1) 全程在 q->mutex 保护下的 for(;;) 循环中反复检查三种情况，任何一次
 *      迭代都从"是否被中止"开始——这是退出条件的唯一权威来源。
 *   2) 队列有数据：出队、按入队时的对称方式递减三项统计（nb_packets、
 *      size、duration，因此水位随消费回升，读线程随即恢复读取），
 *      av_packet_move_ref 把缓冲区所有权零拷贝地转给调用者，回传 serial，
 *      释放 FIFO 里那个只剩壳的节点对象，ret = 1 跳出。
 *   3) 无数据且 block 为 0：立即 ret = 0 返回，供调用者稍后再试或改做别事
 *      （例如解码线程在等待期间还要响应刷帧请求的场景）。
 *   4) 无数据且 block 非 0：SDL_CondWait(q->cond, q->mutex) —— 该调用原子地
 *      "释放 mutex 并挂起线程"，因此不会与生产者 put 形成死锁；被
 *      packet_queue_put_private 的 SDL_CondSignal 或 packet_queue_abort 的
 *      signal 唤醒后，"在返回前重新持有 mutex"，于是回到循环顶部重新判定，
 *      既避免了丢失唤醒，也天然免疫虚假唤醒（spurious wakeup）。
 *   5) 唤醒后先看到 abort_request 则返回 -1，这就是关停路径能打断阻塞的
 *      原因：abort 一定在持锁下改标志并 signal，二者顺序保证不会漏。
 *   6) 注意本函数只 signal 不 broadcast：本播放器每条流只有一个消费者
 *      （一个解码线程），一一对应足够；若将来出现多消费者需改为 broadcast。
 * serial 在 seek 中的作用（与 flush 配合，讲透）：
 *   调用方（解码线程 decoder_decode_frame）保留上一次的 old_serial，取包后
 *   比较：与 d->pkt_serial 不同 ⇒ 期间发生过 flush（即 seek/切流/重播）⇒
 *   avcodec_flush_buffers() 丢弃解码器内部在途帧、finished 复位、
 *   next_pts 回退到 start_pts 重建时间轴；随后还会检查
 *   d->queue->serial == d->pkt_serial，不相等说明刚取的包本身属于旧世代，
 *   直接 av_packet_unref 丢弃并继续循环取包，直到拿到新世代的包为止。
 *   这样"队列内已丢弃 + 队列外已回传"两条路径合起来，实现"seek 后绝不输出
 *   旧位置画面"，而代价只是包上多一个 int。
 * 与读线程反压的关系：本函数把 nb_packets/size/duration 递减，正是
 *   stream_has_enough_packets 与 15MB 字节水位判据的另一半；消费者不取包
 *   时读线程就会因水位满而等待，取包则腾出空间，形成自动配速。实时流
 *   （infinite_buffer == 1）不受该配速约束，队列可无限增长。
 * 被谁调用：解码线程 decoder_decode_frame（block=1）；其他需要窥探队列的
 *   路径可按需 block=0。
 */
static int packet_queue_get(PacketQueue *q, AVPacket *pkt, int block, int *serial) /* 取包：返回 -1 已中止、0 无包、1 取到包；serial 回传该包世代 */
{
    MyAVPacketList pkt1;                                                 /* 从 FIFO 读出的节点（包指针 + 世代号） */
    int ret;                                                             /* 本函数的返回值（-1/0/1） */

    SDL_LockMutex(q->mutex);                                             /* 进入临界区；后续 CondWait 会在等待期间临时释放它 */

    for (;;) {                                                           /* 循环等待：兼容虚假唤醒与"被唤醒后又出现 abort/新包"的状态变化 */
        if (q->abort_request) {                                          /* 每轮先查中止标志：关停时这里是唯一的退出出口 */
            ret = -1;                                                    /* 约定返回值 -1 表示"队列已中止" */
            break;                                                       /* 跳出循环，统一走解锁与返回 */
        }

        if (av_fifo_read(q->pkt_list, &pkt1, 1) >= 0) {                   /* 尝试取一个节点：成功即队列非空 */
            q->nb_packets--;                                             /* 计数递减：水位下降，读线程的"够多了"判据随即失效 */
            q->size -= pkt1.pkt->size + sizeof(pkt1);                     /* 字节水位按入队同式回退，维持 15MB 反压的准确性 */
            q->duration -= pkt1.pkt->duration;                            /* 时长水位回退，保持"队列内已缓冲秒数"一致 */
            av_packet_move_ref(pkt, pkt1.pkt);                            /* 零拷贝移交包内容给调用者（此后 pkt1.pkt 成为空壳） */
            if (serial)                                                   /* 调用方需要世代号时才写回（允许传 NULL 忽略） */
                *serial = pkt1.serial;                                    /* 回传入队时记录的世代号，供调用方识别 flush 后的过期包 */
            av_packet_free(&pkt1.pkt);                                    /* 释放只作容器的空包对象（内容已搬走），避免节点泄漏 */
            ret = 1;                                                      /* 约定返回值 1 表示"成功取到包" */
            break;                                                        /* 结束等待循环 */
        } else if (!block) {                                              /* 队列空且调用方要求非阻塞 */
            ret = 0;                                                      /* 返回值 0 表示"暂时没有包"，调用方可稍后重试 */
            break;                                                        /* 立即返回，绝不挂起调用线程 */
        } else {                                                          /* 队列空且允许阻塞：挂起等待入队或中止 */
            SDL_CondWait(q->cond, q->mutex);                              /* 原子地释放锁并等待；由 put 的 signal 唤醒取包，或由 abort 的 signal 唤醒退出 */
        }                                                                 /* 被唤醒后自动重新持锁，回到 for 循环顶部重新检查全部条件 */
    }
    SDL_UnlockMutex(q->mutex);                                            /* 无论走哪条分支都在这里解锁，保证锁的配对 */
    return ret;                                                           /* 把 -1/0/1 三态结果交给调用方决定后续动作 */
}
/* ============================================================================
 * 【区间起始：源文件第 568 行】
 *
 * decoder_init —— Decoder 抽象的初始化函数
 *
 * 作用：
 *   把一个已经分配好（通常是 VideoState 内嵌成员 auddec/viddec/subdec，
 *   因此生命周期随 VideoState 一起释放）的 Decoder 结构清零，并挂上它
 *   工作所需的三样外部资源：
 *     - d          ：待初始化的解码器上下文（输出参数，调用方提供存储）
 *     - avctx      ：已经 avcodec_alloc_context3 + avcodec_open2 打开的编解码上下文，
 *                    所有权交给 Decoder（decoder_destroy 里会 avcodec_free_context）
 *     - queue      ：本解码器对应的输入包队列（PacketQueue *），即 is->audioq /
 *                    is->videoq / is->subtitleq，由读线程 (read_thread) 持续填充
 *     - empty_queue_cond ：队列空时被 signal 的条件变量。它其实是
 *                    is->continue_read_thread，用于唤醒读线程“我饿了，快点喂包”，
 *                    从而维持解码背压与实时性
 *
 * 关键字段语义（初始值选择的理由）：
 *     - pkt_serial = -1：表示“当前还没有拿到任何一包”。包队列的 serial 从 0 开始
 *       并且每次 seek/flush（packet_queue_flush）时自增。由于 -1 != 队列 serial，
 *       首次取包必然走一次“serial 变化”的分支，从而把解码器状态（next_pts 等）
 *       初始化到 start_pts 基线，并顺带触发一次 avcodec_flush_buffers。
 *     - start_pts = AV_NOPTS_VALUE：音频时间戳缺失时的兜底基准，后续
 *       decoder_start / audio_decode_frame 会填入真正的起始 pts。
 *     - finished / packet_pending / next_pts / decoder_tid 等：依赖 memset 归零。
 *
 * 返回值：
 *     0            成功
 *     AVERROR(ENOMEM)  AVPacket 分配失败
 *
 * 并发语义：
 *   本函数只在解码线程创建之前（stream_component_open 流程内）由单一控制线程调用，
 *   因此对 Decoder 本身的写入无需加锁；但它记录的 queue / empty_queue_cond 之后
 *   会被多个线程（读线程与解码线程）通过 PacketQueue 内部的 mutex/cond 共同访问。
 *
 * 与播放流程的关系：
 *   stream_component_open() -> decoder_init() -> SDL_CreateThread(video/audio/subtitle
 *   解码线程)，解码线程主循环 (video_thread / audio_thread / subtitle_thread) 每轮
 *   调用 decoder_decode_frame 取出一帧，再 frame_queue_peek_writable 写入帧队列。
 * ==========================================================================*/
static int decoder_init(Decoder *d, AVCodecContext *avctx, PacketQueue *queue, SDL_cond *empty_queue_cond) { /* 入参：解码器、编解码上下文、源包队列、用于唤醒读线程的空队列条件变量 */
    memset(d, 0, sizeof(Decoder));                                   /* 整体清零：finished/packet_pending/next_pts/next_pts_tb/decoder_tid 等全部归 0 */
    d->pkt = av_packet_alloc();                                     /* 分配一个复用的 AVPacket，解码线程每轮从队列取包都写回这里，避免频繁分配 */
    if (!d->pkt)                                                    /* 分配失败即内存不足 */
        return AVERROR(ENOMEM);                                     /* 返回 ENOMEM，调用方（stream_component_open）负责回滚已打开的组件 */
    d->avctx = avctx;                                               /* 接管已打开的编解码上下文所有权 */
    d->queue = queue;                                               /* 绑定输入包队列（audioq/videoq/subtitleq 之一） */
    d->empty_queue_cond = empty_queue_cond;                         /* 绑定“队列空”条件变量，即 is->continue_read_thread */
    d->start_pts = AV_NOPTS_VALUE;                                  /* 起始时间戳基线暂置无效，稍后由 decoder_start 设置 */
    d->pkt_serial = -1;                                             /* -1 表示尚未取得任何包，保证首包必然触发一次 flush 与状态重置 */
    return 0;                                                       /* 初始化成功 */
}

/* ============================================================================
 * decoder_decode_frame —— 整个 ffplay 的解码主循环（核心状态机）
 *
 * 作用：
 *   从 d->queue 中取包、送进 libavcodec、再取出解码后的一帧数据，填进调用方
 *   提供的 frame（音视频）或 sub（字幕）。它是 video_thread / audio_thread /
 *   subtitle_thread 三个解码线程共同的“干活”函数。
 *
 * 参数：
 *     d     ：目标解码器
 *     frame ：音视频输出缓冲（AVFrame）。字幕路径下此参数不使用
 *     sub   ：字幕输出缓冲（AVSubtitle）。音视频路径下此参数不使用
 *
 * 返回值语义（调用方严格依赖，非常重要）：
 *     1            成功取到一帧，frame/sub 内容有效，可写入 FrameQueue
 *     0            “本流已结束”：解码器已 drain 完（或字幕包处理完毕），
 *                  d->finished 已被打上当前 serial 标记；调用方应继续下一轮
 *                  循环而不把本轮结果当有效帧（表现为“没取到东西，重试或结束”）
 *    -1 / 负数     出错或被中止（abort_request 置位时返回 -1；ENOMEM 直接返回
 *                  AVERROR(ENOMEM)），调用方应退出解码线程
 *
 * 循环结构（外层 for(;;) 内含三个 do-while 段落，构成一个状态机）：
 *   段 A（serial 一致时的“纯取帧”阶段）：只要手里这一包还属于当前 serial，就不断
 *         avcodec_receive_frame；EAGAIN 则掉出去补包，EOF 则标记 finished 并返回 0，
 *         成功则返回 1。
 *   段 B（取包阶段）：队列空时 signal 读线程；若上一包尚未“消费”完（packet_pending）
 *         就重复使用它，否则 packet_queue_get 阻塞取包；发现 serial 变了就 flush
 *         解码器、清 finished、把 next_pts 复位到 start_pts（seek 后的核心复位点），
 *         并丢弃所有属于旧 serial 的过期包。
 *   段 C（送包 / 字幕解码阶段）：字幕走 avcodec_decode_subtitle2 一步到位；
 *         音视频走 avcodec_send_packet，并在 send 返回 EAGAIN 时（说明上面
 *         receive 已经 EAGAIN、这里还 EAGAIN，属于对端 API 违约）打警告并置
 *         packet_pending 以便下轮重试同一个包。
 *
 * 并发语义：
 *   仅解码线程自己调用本函数，d 与 d->avctx 单线程访问，无需加锁；
 *   与读线程的同步全部通过 PacketQueue 的 mutex/cond 与 abort_request/serial
 *   原子可见的标志位完成：
 *     - d->queue->abort_request：用户退出/关闭流时置 1，本函数立刻返回 -1 终止线程
 *     - d->queue->serial 与 d->pkt_serial 的比较：识别 seek/flush 造成的“代次”变化，
 *       跨代数据一律丢弃，避免 seek 后画面/声音回跳
 *     - SDL_CondSignal(d->empty_queue_cond)：解码饥饿时通知读线程继续读取
 * ==========================================================================*/
static int decoder_decode_frame(Decoder *d, AVFrame *frame, AVSubtitle *sub) { /* 解码主循环：取包→送包→取帧，1=成功一帧，0=需重试或流结束，负数=错误/中止 */
    int ret = AVERROR(EAGAIN);                                      /* 初值 EAGAIN：进入循环即可直接尝试 receive，不依赖是否已有包 */

    for (;;) {                                                      /* 无限循环，直到成功取帧(返回1)、结束(返回0)、出错或中止(返回负/-1) */
        /* ---------------- 段 A：serial 未变化，优先把解码器内部已缓存的帧取出来 ----------------
         * 注意这里是“先 receive 后 send”的顺序，符合 libavcodec 的 send/receive 模型：
         * 解码器可能因为重排（B 帧）内部还留有未输出的帧，必须先把它们榨干再喂新包。
         * 只有当队列 serial 与手中包的 serial 相同（说明手里这一包仍然有效、不是过期代次）
         * 时才有必要去 receive；否则直接跳到段 B 重新取包。
         *------------------------------------------------------------------------*/
        if (d->queue->serial == d->pkt_serial) {                    /* 当前包仍属于最新一代数据（未发生 seek/flush）才尝试取帧 */
            do {                                                    /* 反复 receive：EAGAIN 才跳出取包，成功/EOF 直接 return */
                if (d->queue->abort_request)                        /* 每轮检查中止标志：退出时能迅速打破循环，不会卡在 receive 之后 */
                    return -1;                                      /* 用户要求退出，返回 -1 使解码线程结束 */

                switch (d->avctx->codec_type) {                     /* 按媒体类型分别处理时间戳换算；字幕类型不在这里处理（走段 C 的 avcodec_decode_subtitle2） */
                    case AVMEDIA_TYPE_VIDEO:                        /* ---------- 视频分支 ---------- */
                        ret = avcodec_receive_frame(d->avctx, frame); /* 从解码器取一帧视频，ret 可能 >=0 / EAGAIN / EOF */
                        if (ret >= 0) {                             /* 取帧成功，修正 pts，决定“谁负责重排序” */
                            if (decoder_reorder_pts == -1) {        /* 选项 drp=auto(默认)：交给解码器的 best_effort 时间戳，兼容性最好 */
                                frame->pts = frame->best_effort_timestamp; /* 由 libavcodec 推导出的最可靠显示时间戳 */
                            } else if (!decoder_reorder_pts) {      /* 选项 drp=0(off)：不信任解码器重排，直接用原始包的 dts 当 pts */
                                frame->pts = frame->pkt_dts;        /* 保持包的解码时间戳，等价于“外部自己管顺序”的历史行为 */
                            }                                       /* drp=1(on)：什么都不做，保留解码器给出的 frame->pts */
                        }
                        break;                                      /* 视频分支结束，交给下方的 ret 判定 */
                    case AVMEDIA_TYPE_AUDIO:                        /* ---------- 音频分支 ---------- */
                        ret = avcodec_receive_frame(d->avctx, frame); /* 从解码器取一帧音频 */
                        if (ret >= 0) {                             /* 取帧成功，把 pts 统一换算到“采样点”时基，便于 audio_copy/swr 后继续按样本累加 */
                            AVRational tb = (AVRational){1, frame->sample_rate}; /* 新时基 = 1/采样率，即 1 个 tick 对应 1 个采样点 */
                            if (frame->pts != AV_NOPTS_VALUE)       /* 解码器给了有效 pts：按 pkt_timebase → 采样点时基换算 */
                                frame->pts = av_rescale_q(frame->pts, d->avctx->pkt_timebase, tb); /* 精确换算，避免浮点误差 */
                            else if (d->next_pts != AV_NOPTS_VALUE) /* pts 缺失：用上一帧推算出的 next_pts 顶替（连续播放不跳时间） */
                                frame->pts = av_rescale_q(d->next_pts, d->next_pts_tb, tb); /* 把记忆中的时基换算到采样点时基 */
                            if (frame->pts != AV_NOPTS_VALUE) {     /* 只要最终拿到了有效 pts，就更新推算基准 */
                                d->next_pts = frame->pts + frame->nb_samples; /* 下一帧的理论起始 = 本帧起始 + 本帧样本数 */
                                d->next_pts_tb = tb;                /* 记住该基准所在时基（1/采样率） */
                            }
                        }
                        break;                                      /* 音频分支结束 */
                }
                /* receive 结果的三分支判定：EOF 表示解码器已彻底排空（此前 send 过 NULL），
                 * 此时把 finished 打上当前 serial 记号（表示“这一代数据已播完”），
                 * flush 掉解码器内部状态以便下次复用，返回 0 让上层把 EOF 事件反映到帧队列/时钟。
                 * 成功则直接返回 1；其余（EAGAIN）继续循环去取包。 */
                if (ret == AVERROR_EOF) {                           /* 解码器内部与输入都已耗尽，真正播到该代数据的末尾 */
                    d->finished = d->pkt_serial;                    /* 记录“哪个 serial 已放完”，供 seek 后区分新旧代次（seek 后 serial 变化即失效） */
                    avcodec_flush_buffers(d->avctx);                /* 清空解码器内部残留，保证下次打开/复用干净 */
                    return 0;                                       /* 返回 0：无新帧，流结束（上层据此刷新队列并输出 EOF） */
                }
                if (ret >= 0)                                       /* 成功取到一帧 */
                    return 1;                                       /* 返回 1：frame 内容有效，上层可写入 FrameQueue */
            } while (ret != AVERROR(EAGAIN));                       /* 只有 EAGAIN（需要更多输入包）才跳出段 A 去取包 */
        }                                                           /* serial 不一致时跳过段 A，直接去取新包 */

        /* ---------------- 段 B：阻塞式取包，并处理 seek/flush 带来的 serial 变化 ----------------
         * 循环不变式：跳出时 d->pkt 中一定装着属于最新 serial 的包，
         * 或者 d->packet_pending 已被消费（复用上一轮 send 不进去的那个包）。
         * 若取到的包 serial 落后于队列 serial（读线程已经 flush 过队列，比如发生了 seek），
         * 就把这个过期包 unref 丢弃并继续循环，直到拿到当代包为止。
         *------------------------------------------------------------------------*/
        do {
            if (d->queue->nb_packets == 0)                          /* 输入包队列空 = 解码器饥饿 */
                SDL_CondSignal(d->empty_queue_cond);                /* 唤醒等待中的读线程，让它继续读取/入队（维持背压与低延迟） */
            if (d->packet_pending) {                                /* 上一轮 send_packet 返回 EAGAIN 留下的“待重发”包 */
                d->packet_pending = 0;                              /* 本轮直接复用该包，不再从队列重复取包（避免丢包） */
            } else {
                int old_serial = d->pkt_serial;                     /* 记下旧代次号，用于判断本轮取包前后是否发生了 seek/flush */
                if (packet_queue_get(d->queue, d->pkt, 1, &d->pkt_serial) < 0) /* block=1：无包时阻塞等待；返回 <0 表示 abort 或出错 */
                    return -1;                                      /* 队列被中止（退出流程），解码线程结束 */
                if (old_serial != d->pkt_serial) {                  /* 代次变了 => 期间发生过 seek，解码器与时间推算必须整体复位 */
                    avcodec_flush_buffers(d->avctx);                /* 丢弃解码器内部旧参考帧，防止花屏/新旧混合 */
                    d->finished = 0;                                /* 清除“已播完”标记，新代次尚未结束 */
                    d->next_pts = d->start_pts;                     /* 音频时间推算基准回到 seek 目标位置 */
                    d->next_pts_tb = d->start_pts_tb;               /* 同时复位其时基 */
                }
            }
            if (d->queue->serial == d->pkt_serial)                  /* 手中包仍是当代数据 */
                break;                                              /* 取包阶段完成，进入段 C */
            av_packet_unref(d->pkt);                                /* 是 seek 前的陈旧包：释放其引用后丢弃，继续等当代包 */
        } while (1);                                                /* 直到拿到当代包为止（abort 时由 packet_queue_get 返回负值出口） */

        /* ---------------- 段 C：把包交给解码器。字幕与音视频走完全不同的 API ---------------- */
        if (d->avctx->codec_type == AVMEDIA_TYPE_SUBTITLE) {        /* ---------- 字幕分支：一步式老 API ---------- */
            int got_frame = 0;                                      /* 字幕解码是否产出内容，avcodec_decode_subtitle2 用出参告知 */
            ret = avcodec_decode_subtitle2(d->avctx, sub, &got_frame, d->pkt); /* 直接解码 AVSubtitle；不能用 send/receive 模型（字幕无帧队列重排需求） */
            if (ret < 0) {                                          /* 解码报错 */
                ret = AVERROR(EAGAIN);                              /* 容错策略：把错误降级为 EAGAIN，跳过坏字幕继续找下一包，不让整个播放失败 */
            } else {
                if (got_frame && !d->pkt->data) {                   /* 产出了字幕，且当前是 flush 用的空包（pkt->data 为空） */
                    d->packet_pending = 1;                          /* 空包不能被 unref 消费掉，标记待处理以便下轮把这次结果继续交付 */
                }
                ret = got_frame ? 0 : (d->pkt->data ? AVERROR(EAGAIN) : AVERROR_EOF); /* 有内容→0；普通包无内容→EAGAIN 继续喂；空包且无内容→EOF 表示排空 */
            }
            av_packet_unref(d->pkt);                                /* 字幕路径处理完立即释放包引用，避免长时间持有输入 buffer */
        } else {                                                    /* ---------- 音视频分支：send_packet 走新 API ---------- */
            if (d->pkt->buf && !d->pkt->opaque_ref) {               /* 有实际数据的包、且尚未挂载私有信息时，附带记录包在文件中的字节位置 */
                FrameData *fd;                                      /* 帧附加信息载体，最终会被 frame_queue 复制到 Frame.pos 供进度显示/seek 校准 */

                d->pkt->opaque_ref = av_buffer_allocz(sizeof(*fd)); /* 分配并清零一个 opaque_ref，随包生命周期自动释放（allocz 保证字段初值为 -1/0 之外的安全值） */
                if (!d->pkt->opaque_ref)                            /* 分配失败 */
                    return AVERROR(ENOMEM);                         /* 直接向上返回内存错误，解码线程将退出 */
                fd = (FrameData*)d->pkt->opaque_ref->data;          /* 取得私有数据结构指针 */
                fd->pkt_pos = d->pkt->pos;                          /* 保存 demuxer 记录的包字节偏移，-1 表示流不可定位 */
            }

            if (avcodec_send_packet(d->avctx, d->pkt) == AVERROR(EAGAIN)) { /* 正常情况 send 只会返回 0/EAGAIN/EOF/错误；EAGAIN 意味着解码器内部满，但上面 receive 已经返回过 EAGAIN */
                av_log(d->avctx, AV_LOG_ERROR, "Receive_frame and send_packet both returned EAGAIN, which is an API violation.\n"); /* libavcodec 契约要求二者不能同时 EAGAIN，出现即记录错误日志 */
                d->packet_pending = 1;                              /* 保留该包（不 unref），下一轮段 B 会走 packet_pending 分支重发 */
            } else {
                av_packet_unref(d->pkt);                            /* 送包成功（或 EOF/错误），释放引用，下一轮再取新包 */
            }
        }
    }                                                               /* 外层循环：未 return 时回到段 A 再次尝试 receive */
}

/* ----------------------------------------------------------------------------
 * decoder_destroy —— 释放 decoder_init/组件打开阶段申请的资源
 *   参数 d：目标解码器。注意这里只释放 Decoder 内部持有的对象（AVPacket 与
 *   AVCodecContext），不释放 Decoder 结构本身——它通常是 VideoState 的内嵌成员，
 *   随 stream_close/stream_component_close 的外层生命周期统一管理。
 *   调用前置条件：对应解码线程（d->decoder_tid）已经 join 完毕，否则会出现
 *   对已被 free 的 avctx 的悬垂访问。avcodec_free_context 会把指针置 NULL，
 *   av_packet_free 同理，重复调用安全（幂等）。
 * --------------------------------------------------------------------------*/
static void decoder_destroy(Decoder *d) {                           /* 无返回值，纯资源回收 */
    av_packet_free(&d->pkt);                                        /* 释放复用的 AVPacket 并把 d->pkt 置 NULL */
    avcodec_free_context(&d->avctx);                                /* 关闭并释放编解码上下文，d->avctx 置 NULL */
}

/* ----------------------------------------------------------------------------
 * frame_queue_unref_item —— 释放单个 Frame 槽位所持有的一份数据
 *   参数 vp：帧队列中某个槽位。
 *   作用：av_frame_unref 归还该 AVFrame 引用到的 buffer（不解 alloc，帧对象由
 *   frame_queue_init 一次性分配、反复复用，这是 ffplay 避免逐帧 malloc 的关键设计）；
 *   avsubtitle_free 释放 AVSubtitle 内部由解码器分配的字幕位图/文本数据。
 *   与 ref 计数的关系：FrameQueue 通过 frame_queue_push/frame_queue_prev 的
 *   rindex_shown 等索引管理“可见/已写未读”，而每个 Frame 的 keep_last 复用
 *   （视频最后一帧不擦屏）也依赖在覆写前调用本函数，把上一帧彻底放开引用计数，
 *   防止 buffer 泄漏与画面残影。
 * --------------------------------------------------------------------------*/
static void frame_queue_unref_item(Frame *vp)                       /* 入参：待清空的帧槽位 */
{
    av_frame_unref(vp->frame);                                      /* 释放 AVFrame 的缓冲引用，保留 AVFrame 对象本身以供复用 */
    avsubtitle_free(&vp->sub);                                      /* 释放 AVSubtitle 内部数据（字幕位图等） */
}

/* ----------------------------------------------------------------------------
 * frame_queue_init —— 创建帧队列（pictq / sampq / subpq 共用）
 *   参数：
 *     f        ：待初始化的 FrameQueue（通常是 VideoState 内嵌成员）
 *     pktq     ：配套的包队列，用于让帧队列感知 serial/abort（frame_queue_peek_writable
 *                在队列满时会检查 pktq->abort_request 以便退出）
 *     max_size ：期望的队列深度（帧数），用于控制缓冲与延迟
 *     keep_last ：非 0 表示覆写槽位前先保留上一帧（视频/字幕置 1，避免擦出黑屏；
 *                音频置 0，无需保留）
 *   返回：0 成功；AVERROR(ENOMEM) 表示锁/条件变量/AVFrame 分配失败。
 *   部分失败说明：mutex 创建成功后若 cond 创建失败，本函数直接返回而不会销毁已建的
 *   mutex（沿用 ffplay 上游写法）；但调用方 stream_component_open 的失败路径会走到
 *   stream_close -> frame_queue_destroy，因此仍会尝试释放。
 *   内存策略：一次为 max_size 个槽位各自 av_frame_alloc()，之后运行期只 unref/ref，
 *   不再分配帧对象，从而避免解码/渲染热路径上的分配抖动。
 *   数组上限：FRAME_QUEUE_SIZE 是静态数组容量，故用 FFMIN 夹紧 max_size 防越界。
 * --------------------------------------------------------------------------*/
static int frame_queue_init(FrameQueue *f, PacketQueue *pktq, int max_size, int keep_last) /* 入参见上；返回 0 或 AVERROR(ENOMEM) */
{
    int i;                                                          /* 槽位遍历下标 */
    memset(f, 0, sizeof(FrameQueue));                               /* 清零：rindex/windex/size/rindex_shown 等索引全部归 0 */
    if (!(f->mutex = SDL_CreateMutex())) {                          /* 创建帧队列互斥锁，生产者(解码线程)与消费者(渲染/音频回调)共用 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateMutex(): %s\n", SDL_GetError()); /* 记录 SDL 失败原因（FATAL 级别） */
        return AVERROR(ENOMEM);                                     /* 锁创建失败按内存不足上抛 */
    }
    if (!(f->cond = SDL_CreateCond())) {                            /* 创建条件变量，用于“等待有帧可读/有槽可写”的阻塞与唤醒 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError()); /* 记录 SDL 失败原因 */
        return AVERROR(ENOMEM);                                     /* 条件变量创建失败上抛 */
    }
    f->pktq = pktq;                                                 /* 关联包队列：帧队列由此获得 serial 与 abort_request 视图 */
    f->max_size = FFMIN(max_size, FRAME_QUEUE_SIZE);                /* 夹紧到静态数组容量，防止越界写入 */
    f->keep_last = !!keep_last;                                     /* 规整为 0/1 布尔标志 */
    for (i = 0; i < f->max_size; i++)                               /* 预分配所有槽位的 AVFrame */
        if (!(f->queue[i].frame = av_frame_alloc()))                /* 某个槽位分配失败 */
            return AVERROR(ENOMEM);                                 /* 上抛内存错误，已分配的槽位留给 frame_queue_destroy 回收 */
    return 0;                                                       /* 初始化成功 */
}

/* ----------------------------------------------------------------------------
 * frame_queue_destroy —— 销毁帧队列，回收 frame_queue_init 申请的全部资源
 *   参数 f：目标 FrameQueue。
 *   做法：对全部 max_size 个槽位（而不只是当前 size 个）先 frame_queue_unref_item
 *   释放残留数据，再 av_frame_free 释放帧对象本身——遍历全量是因为 keep_last 场景下
 *   槽位可能残留尚未被消费、但 size 计数已不再计入的引用，逐项 unref 才能保证
 *   引用计数归零、无 buffer 泄漏。
 *   随后销毁锁与条件变量。
 *   并发前置条件：必须在解码线程与渲染/音频回调全部停止（线程已 join、SDL 音频关闭）
 *   之后调用，否则可能出现对已销毁 mutex 的访问或未 unref 数据的泄漏。
 *   注意：f->queue 是结构体内嵌的静态数组，不需要（也不能）free。
 * --------------------------------------------------------------------------*/
static void frame_queue_destroy(FrameQueue *f)                      /* 无返回值，纯销毁 */
{
    int i;                                                          /* 槽位遍历下标 */
    for (i = 0; i < f->max_size; i++) {                             /* 遍历全部槽位（含当前未处于可读区间的残留项） */
        Frame *vp = &f->queue[i];                                   /* 取第 i 个帧槽位 */
        frame_queue_unref_item(vp);                                 /* 释放该槽位仍持有的 AVFrame 缓冲与 AVSubtitle 数据 */
        av_frame_free(&vp->frame);                                  /* 释放 AVFrame 对象本身并置 NULL */
    }
    SDL_DestroyMutex(f->mutex);                                     /* 销毁互斥锁 */
    SDL_DestroyCond(f->cond);                                       /* 销毁条件变量 */
}

/*
 * frame_queue_signal —— 唤醒挂起在帧队列条件变量上的线程
 *
 * 作用：向 FrameQueue 的 cond 发送一次唤醒信号，把一个正在 SDL_CondWait
 * 中睡死的线程叫醒。帧队列本身没有“关闭”语义，唯一能让 peek_writable /
 * peek_readable 从等待中脱身的办法就是“条件满足”或“abort_request 置位”，
 * 后者必须搭配一次 signal，否则等待方看不到条件变化，会永久阻塞。
 *
 * 参数：f 目标帧队列（video/audio/subtitle 三选一）。
 * 返回：无。
 *
 * 并发语义：SDL 的 CondSignal 必须在持有该 cond 所属 mutex 时调用（否则
 * 存在“丢失唤醒”竞态：等待方刚判断完条件、尚未进入 wait 时信号已经发出）。
 * 这里严格遵循 lock -> signal -> unlock 顺序。
 *
 * 与播放流程的关系：主要在 decoder_abort / stream_close / 流切换等终止路径
 * 调用，用于打断卡在取帧上的解码或显示线程，使随后的 SDL_WaitThread(join)
 * 不会死锁。
 */
static void frame_queue_signal(FrameQueue *f) /* 唤醒帧队列上阻塞的等待者，配合 abort 解除死等 */
{
    SDL_LockMutex(f->mutex); /* SDL 要求先发条件变量信号前持有对应互斥锁，避免丢失唤醒 */
    SDL_CondSignal(f->cond); /* 唤醒一个等待方（可能来自 peek_writable 或 peek_readable） */
    SDL_UnlockMutex(f->mutex); /* 解锁，被唤醒线程自己重新持锁后再判断条件 */
}

/*
 * frame_queue_peek —— 查看“下一个将要显示”的帧，只读不推进
 *
 * FrameQueue 是固定容量的环形缓冲：queue[FRAME_QUEUE_SIZE]、max_size 为
 * 实际容量（min(请求值, FRAME_QUEUE_SIZE)）、windex 写指针、rindex 读指针，
 * 所有下标都用 % max_size 回绕。size 是队列内已入队帧数。
 *
 * rindex_shown（0/1）是 keep_last 模式专用的“影子位”：当队列开启了
 * keep_last，最后一帧在被 frame_queue_next 第一次调用时只把该位置 1 而
 * 不真正出队，于是：
 *   rindex            -> 当前正在屏幕上显示的那一帧（frame_queue_peek_last）
 *   rindex+rindex_shown -> 下一帧待显示（本函数）
 *
 * 参数：f 目标帧队列。
 * 返回：指向槽位 Frame 的指针，永不为 NULL（即使队列实际为空，返回的也
 * 是一个陈旧槽位，调用方应先用 frame_queue_nb_remaining 判断）。
 *
 * 并发：不加锁，属于“调用方约定单线程访问”的轻量读取。真正需要阻塞等待
 * 的场景请使用 frame_queue_peek_readable。
 */
static Frame *frame_queue_peek(FrameQueue *f) /* 查看下一个待显示帧，不推进队列，也不加锁 */
{
    return &f->queue[(f->rindex + f->rindex_shown) % f->max_size]; /* 读指针加上 keep_last 影子位后对容量取模，实现环形回绕 */
}

/*
 * frame_queue_peek_next —— 前瞻“下下一帧”
 *
 * 在 peek 的基础上再往前走一格，用于同步逻辑提前拿到即将显示的下一帧
 * （典型是音频主时钟更新时读取下一视频帧的 pts，判断是否已经落后需要丢帧）。
 * 返回指针不判空、不推进、不加锁，语义与 peek 相同。
 */
static Frame *frame_queue_peek_next(FrameQueue *f) /* 前瞻再下一帧，供同步逻辑预取下一帧的时间戳 */
{
    return &f->queue[(f->rindex + f->rindex_shown + 1) % f->max_size]; /* 在当前待显示位置基础上加一个槽位并回绕 */
}

/*
 * frame_queue_peek_last —— 取“最后已显示/正在显示”的那一帧
 *
 * 直接按 rindex 索引（注意：不是取模，因为 rindex 始终已被维护在合法区间内，
 * 前移处已做回绕）。视频显示函数 video_image_display 用它重绘当前帧，这样
 * 即使没有新帧到来（窗口 resize、SDL_WINDOWEVENT_EXPOSED、暂停），屏幕上
 * 也始终有内容而不会黑屏闪烁；配合 keep_last，该槽位不会被生产者覆写。
 */
static Frame *frame_queue_peek_last(FrameQueue *f) /* 取当前正在显示的那一帧，重绘与暂停时避免黑屏 */
{
    return &f->queue[f->rindex]; /* 直接按读指针索引，读指针维护时已保证在合法区间 */
}

/*
 * frame_queue_peek_writable —— 生产者取可写槽位（满则阻塞）
 *
 * 调用者是解码线程（decode_video / decode_audio / decode_subtitle）：
 * 先取到槽位，填充 frame/pts/serial/pos 等字段，再调用 frame_queue_push
 * 正式提交。
 *
 * 阻塞与并发：
 *   1) 先加锁，再用 while 循环判断“队列已满(size >= max_size)且未请求中止”，
 *      条件不满足时 SDL_CondWait 挂起。用 while 而不是 if 是为了吸收操作系统的
 *      虚假唤醒(spurious wakeup)，也保证被唤醒后重新校验条件。
 *   2) 唤醒来源：消费者的 frame_queue_next（腾出空位）、frame_queue_signal。
 *   3) abort_request 位于关联的 PacketQueue（f->pktq），是全局中止位；
 *      一旦置位立即跳出等待并返回 NULL，解码线程据此结束循环。
 *
 * 返回：可写的 Frame 槽位指针；中止时 NULL。
 * 说明：返回 NULL 时调用方不得写入，也不得再 push。
 */
static Frame *frame_queue_peek_writable(FrameQueue *f) /* 生产者取可写槽位，队列满时在此阻塞 */
{
    /* wait until we have space to put a new frame */
/*
 * 内部逻辑：等待空位 —— 生产者的背压点
 *
 * size 表示队列中已提交帧数，与 max_size 比较即“是否还有空槽”。这里的
 * 等待构成解码线程与显示线程之间的背压（back-pressure）：显示不消费，
 * 解码就停在这里，从而不会无限吃内存；abort_request 是唯一的逃逸出口。
 */
    SDL_LockMutex(f->mutex); /* 加锁后进入条件等待，与消费者的出队互斥 */
    while (f->size >= f->max_size && /* 队列已满且未中止则继续等待，用 while 吸收虚假唤醒 */
           !f->pktq->abort_request) { /* 中止标志来自关联的包队列，任何线程置位都能让本线程脱身 */
        SDL_CondWait(f->cond, f->mutex); /* 原子地释放锁并挂起，被信号唤醒后重新持锁再判条件 */
    }
    SDL_UnlockMutex(f->mutex); /* 退出等待后先解锁，后续读中止标志无需持锁 */

    if (f->pktq->abort_request) /* 统一的中止出口 */
        return NULL; /* 已请求中止，调用方不得写入也不得提交 */

    return &f->queue[f->windex]; /* 返回写指针槽位，填充完毕后必须调用 frame_queue_push 提交 */
}

/*
 * frame_queue_peek_readable —— 消费者取可读帧（空则阻塞）
 *
 * 调用者是渲染侧：图像刷新循环取视频帧、音频回调取音频帧、字幕显示取字幕帧。
 *
 * 阻塞与并发：
 *   1) 可读帧数的判据是 size - rindex_shown > 0。size 包含被 keep_last 保住
 *      的那一帧，所以要减去 rindex_shown，否则会误认为还有一帧可显示。
 *   2) 条件不满足时在 cond 上 while 等待，唤醒来源是生产者的 frame_queue_push
 *      （新帧入队）以及 frame_queue_signal（中止）。
 *   3) abort_request 置位后返回 NULL，调用方（display 循环 / audio_callback）
 *      看到 NULL 就退出，不阻塞进程退出。
 *
 * 返回：当前待显示的 Frame 指针；中止时 NULL。
 * 消费完必须调用 frame_queue_next 推进队列，否则会一直读到同一帧。
 */
static Frame *frame_queue_peek_readable(FrameQueue *f) /* 消费者取可读帧，无新帧时在此阻塞 */
{
    /* wait until we have a readable a new frame */
/*
 * 内部逻辑：等待新帧 —— 消费者的取帧点
 *
 * 与 peek_writable 共用同一把 mutex 和同一个 cond，生产者与消费者互相
 * 唤醒。返回后调用方持有裸 Frame 指针，期间不要并发调用 frame_queue_next，
 * 否则该槽位的引用可能已被释放。
 */
    SDL_LockMutex(f->mutex); /* 加锁保护对队列计数与已展示标志的判断 */
    while (f->size - f->rindex_shown <= 0 && /* 可读帧数等于计数减去已展示的保帧，为 0 表示全部已上屏 */
           !f->pktq->abort_request) { /* 中止时立即跳出等待，避免线程永久阻塞 */
        SDL_CondWait(f->cond, f->mutex); /* 挂起直到有新帧入队或被信号唤醒 */
    }
    SDL_UnlockMutex(f->mutex); /* 解锁 */

    if (f->pktq->abort_request) /* 中止检查 */
        return NULL; /* 返回空指针，显示循环或音频回调据此退出 */

    return &f->queue[(f->rindex + f->rindex_shown) % f->max_size]; /* 返回当前待显示槽位，消费完须调用 frame_queue_next 推进 */
}

/*
 * frame_queue_push —— 生产者提交一帧
 *
 * 与 peek_writable 成对：peek 拿到 windex 指向的槽位，填充完毕后 push 把写
 * 指针前移（并回绕）、计数加一、唤醒一个等待者。
 *
 * 顺序细节：windex 的自增在锁外进行是安全的，因为 windex 只有生产者线程写；
 * 而 size 的修改与 signal 必须一起放在锁内，保证等待方看到 size 变化时
 * 一定能收到通知。
 */
static void frame_queue_push(FrameQueue *f) /* 生产者提交一帧，推进写指针并唤醒等待者 */
{
    if (++f->windex == f->max_size) /* 写指针前移，到达数组末尾回绕到 0 */
        f->windex = 0; /* 环形缓冲回绕 */
    SDL_LockMutex(f->mutex); /* 计数修改与通知必须原子完成 */
    f->size++; /* 新增一帧可读，可能唤醒阻塞在空位上的生产者 */
    SDL_CondSignal(f->cond); /* 唤醒正在等待可读帧的消费者 */
    SDL_UnlockMutex(f->mutex); /* 释放锁 */
}

/*
 * frame_queue_next —— 消费者消费完当前帧后推进队列
 *
 * 两条路径：
 *   A. keep_last 且 rindex_shown == 0：说明这是“最后一帧的第一次 next”，
 *      此时不能真的丢帧，只把 rindex_shown 置 1 后返回。效果是该帧继续留在
 *      队列里充当“当前显示帧”，peek_last 仍能读到它，同时生产者可写入的
 *      空位少了一个（size 未变）。
 *   B. 正常路径：frame_queue_unref_item 释放槽位持有的 AVFrame / AVSubtitle
 *      引用，rindex 前移并回绕，size 减一，signal 唤醒因队列满而阻塞的
 *      生产者（peek_writable）。
 *
 * 并发：unref 与 rindex 更新只有消费者线程做；size 的减与 signal 在锁内完成。
 * 与播放流程的关系：视频/字幕在绘制完成后调用；音频在把样本拷给 SDL 音频
 * 缓冲后调用，是驱动队列流动的唯一动力。
 */
static void frame_queue_next(FrameQueue *f) /* 消费完当前帧后推进队列，keep_last 下首次调用只标记不丢帧 */
{
/*
 * 内部逻辑：keep_last 分支 —— 最后一帧不被立刻丢弃
 *
 * 视频/音频队列都以 keep_last=1 创建。若没有这段保护，队列排空后
 * frame_queue_peek_last 会读到已被生产者覆写的脏槽位，表现为画面花屏或
 * 引用计数被提前释放导致崩溃。
 */
    if (f->keep_last && !f->rindex_shown) { /* 保帧模式首次推进时只把影子位置 1，当前显示帧继续留在队列 */
        f->rindex_shown = 1; /* 标记最后一帧已展示，此后该槽位不再可写 */
        return; /* 尚未真正出队，直接返回 */
    }
    frame_queue_unref_item(&f->queue[f->rindex]); /* 释放该槽位持有的帧或字幕引用，真正腾出容量 */
    if (++f->rindex == f->max_size) /* 读指针前移 */
        f->rindex = 0; /* 环形回绕 */
    SDL_LockMutex(f->mutex); /* 加锁更新计数 */
    f->size--; /* 腾出一个空位，可能解除生产者的满阻塞 */
    SDL_CondSignal(f->cond); /* 唤醒等待空位的 peek_writable */
    SDL_UnlockMutex(f->mutex); /* 释放锁 */
}

/* return the number of undisplayed frames in the queue */
static int frame_queue_nb_remaining(FrameQueue *f) /* 返回队列中尚未显示的帧数，供显示前判断有无新帧 */
{
    return f->size - f->rindex_shown; /* 计数含保帧，减去已展示标志才是真正待显示数量 */
}

/*
 * frame_queue_last_pos —— 取“最后一次已显示帧”在输入流中的字节偏移
 *
 * 用途：退出播放或 -stats 统计时，把播放位置回退到真正显示出来的位置，
 * 避免下次 seek 恢复到超前于用户所见画面的位置。
 *
 * serial 世代号：每次 seek 会让 PacketQueue.serial 递增，解码线程把当时的
 * serial 抄进 Frame.serial。队列里因此可能同时残留“旧世代”的过期帧。
 * 只有 fp->serial == f->pktq->serial 才说明这一帧属于当前这一次播放会话，
 * 其 pos 才有意义；否则返回 -1 表示“位置未知”。
 *
 * 返回：>=0 的字节偏移，或 -1。
 */
/* return last shown position */
static int64_t frame_queue_last_pos(FrameQueue *f) /* 返回最后已显示帧在输入流中的字节偏移，未知时为 -1 */
{
    Frame *fp = &f->queue[f->rindex]; /* 按读指针取最后已显示槽位，该槽位保存过 pos 字段 */
    if (f->rindex_shown && fp->serial == f->pktq->serial) /* 必须确实展示过，且世代号与当前包队列一致，位置才可信 */
        return fp->pos; /* 该帧解码时对应数据包的起始字节偏移 */
    else /* 两个分支的兜底，位置不可信时返回 -1 */
        return -1; /* 无有效位置，调用方按位置未知处理 */
}

/*
 * decoder_abort —— 安全终止一个解码线程
 *
 * 四步走，顺序不可颠倒：
 *   1) packet_queue_abort：置位 abort_request 并唤醒包队列上的等待者，
 *      让阻塞在 packet_queue_get 的解码循环尽快返回 -1 退出。
 *   2) frame_queue_signal：解码线程也可能卡在 frame_queue_peek_writable，
 *      必须再唤醒帧队列的 cond，否则 join 会永久等待（abort 位已置但无人
 *      重新检查条件）。
 *   3) SDL_WaitThread：阻塞等待线程真正结束并回收其资源，第二参数 NULL 表示
 *      不取返回值。
 *   4) packet_queue_flush：丢弃队列里残留的 AVPacket，复位计数并把 serial
 *      再推进一次，保证后续若有旧数据也不会被误认为新世代。
 *
 * 之后把 decoder_tid 置 NULL，防止重复 join 造成崩溃。
 */
static void decoder_abort(Decoder *d, FrameQueue *fq) /* 终止解码线程：打断两处阻塞、join 线程并清空包队列 */
{
    packet_queue_abort(d->queue); /* 置位中止标志并唤醒包队列等待者，使解码循环退出 */
    frame_queue_signal(fq); /* 唤醒可能卡在取可写槽位上的线程，否则下一步 join 会死锁 */
    SDL_WaitThread(d->decoder_tid, NULL); /* 等待解码线程真正结束并回收线程资源，不取返回值 */
    d->decoder_tid = NULL; /* 清空线程句柄，避免重复 join */
    packet_queue_flush(d->queue); /* 丢弃未解码的数据包并复位世代相关状态 */
}

/*
 * fill_rectangle —— 用当前绘制颜色填充矩形的内联小工具
 *
 * 颜色不在参数里，而由调用前的 SDL_SetRenderDrawColor(renderer, r,g,b,a) 决定，
 * 这是 SDL_Renderer 的隐式全局状态。棋盘格背景、纯色背景、SDL 音频波形显示
 * 都基于它。
 *
 * w 或 h 为 0 时直接跳过：SDL_RenderFillRect 对空矩形行为无意义，且不同
 * 渲染后端（软件/OpenGL/Vulkan 模拟）可能报警。
 * renderer 是文件级全局 SDL_Renderer 指针（由创建窗口时初始化）。
 */
static inline void fill_rectangle(int x, int y, int w, int h) /* 以渲染器当前设置的绘制颜色填充矩形，是背景绘制原语 */
{
    SDL_Rect rect; /* 栈上矩形结构，仅本次调用有效 */
    rect.x = x; /* 矩形左上角横坐标 */
    rect.y = y; /* 矩形左上角纵坐标 */
    rect.w = w; /* 矩形宽度 */
    rect.h = h; /* 矩形高度 */
    if (w && h) /* 宽高任一为 0 时跳过，避免无意义的空矩形绘制 */
        SDL_RenderFillRect(renderer, &rect); /* 用当前绘制颜色填充该区域，渲染器全局状态决定颜色 */
}

/*
 * realloc_texture —— 按需重建 SDL 流式纹理
 *
 * 作用：保证 *texture 是一块“像素格式、宽、高都符合新要求”的
 * SDL_TEXTUREACCESS_STREAMING 纹理；不满足则销毁旧的并新建，可选地把内容
 * 清零。因为返回的是指针的指针，调用方无需自己重新取纹理。
 *
 * 参数：
 *   texture      纹理指针的地址（视频 vid_texture / 字幕 sub_texture）
 *   new_format   目标 SDL 像素格式
 *   new_width/new_height 目标尺寸（对应 AVFrame 的宽高）
 *   blendmode    混合模式：含 alpha 用 SDL_BLENDMODE_BLEND，否则 NONE
 *   init_texture 是否把新纹理 memset 成全 0（透明黑）
 *
 * 返回：0 成功（包含“无需重建”的情况）；-1 失败（创建/设混合模式/锁定失败）。
 *
 * 重建判据：指针为空、SDL_QueryTexture 查询失败、宽或高变化、像素格式变化。
 * 因此逐帧调用代价很低（只多一次 QueryTexture），可安全地放在每帧路径上。
 * 视频路径传 init_texture=0 省一次全量写；字幕路径必须传 1，否则未覆盖区域
 * 是垃圾显存，会渲染出彩噪。
 */
static int realloc_texture(SDL_Texture **texture, Uint32 new_format, int new_width, int new_height, SDL_BlendMode blendmode, int init_texture) /* 纹理不存在或尺寸格式不匹配时销毁重建为流式纹理 */
{
    Uint32 format; /* 承接查询到的旧纹理像素格式 */
    int access, w, h; /* 承接查询到的访问方式与旧宽高 */
/*
 * 内部逻辑：是否需要重建
 *
 * 短路顺序很关键：先判空指针，再 QueryTexture；查询失败（纹理已失效或
 * 被驱动回收）也要当作“需要重建”，否则会拿着失效句柄继续上传。
 * 尺寸与格式都一致时整段跳过，只付出一次查询的开销。
 */
    if (!*texture || SDL_QueryTexture(*texture, &format, &access, &w, &h) < 0 || new_width != w || new_height != h || new_format != format) { /* 重建判据：无纹理、查询失败、宽或高变化、像素格式变化 */
        void *pixels; /* 锁定纹理得到的可写像素指针 */
        int pitch; /* 纹理每行字节数，用于按整块面积清零 */
        if (*texture) /* 仅当旧纹理存在时才需要先销毁 */
            SDL_DestroyTexture(*texture); /* 释放旧纹理的驱动侧资源 */
        if (!(*texture = SDL_CreateTexture(renderer, new_format, SDL_TEXTUREACCESS_STREAMING, new_width, new_height))) /* 以流式访问新建纹理，适合每帧由 CPU 上传像素 */
            return -1; /* 创建失败，调用方放弃本帧绘制 */
        if (SDL_SetTextureBlendMode(*texture, blendmode) < 0) /* 设定混合模式，带 alpha 的格式必须为混合 */
            return -1; /* 混合模式设置失败也视为不可用 */
        if (init_texture) { /* 字幕等需要透明初值的纹理才清零，视频路径可跳过 */
            if (SDL_LockTexture(*texture, NULL, &pixels, &pitch) < 0) /* 锁定整块纹理取得写指针 */
                return -1; /* 锁定失败按错误处理 */
            memset(pixels, 0, pitch * new_height); /* 整块填 0，即全透明黑色，消除未初始化显存噪点 */
            SDL_UnlockTexture(*texture); /* 提交清零结果 */
        }
        av_log(NULL, AV_LOG_VERBOSE, "Created %dx%d texture with %s.\n", new_width, new_height, SDL_GetPixelFormatName(new_format)); /* 记录新纹理规格与格式名，便于排查格式协商问题 */
    }
    return 0; /* 纹理就绪，包含无需重建的情况 */
}

/*
 * calculate_display_rect —— 计算等比适配后的画面显示矩形（含黑边居中）
 *
 * 输入屏幕可用区 (scr_xleft, scr_ytop, scr_width, scr_height)（全屏时为整个
 * 桌面，窗口模式为窗口客户区，多显示器时 xleft/ytop 为该显示器原点），
 * 以及画面像素宽高 pic_width/pic_height 与样本宽高比 pic_sar。
 *
 * 步骤：
 *   1) DAR = SAR × (pic_width / pic_height)，SAR 非法（<=0 或缺失）时退化为 1:1。
 *   2) 先按“高度铺满窗口”求宽：width = height × DAR，& ~1 强制为偶数。
 *   3) 若算出的宽超出窗口，则改成“宽度铺满”反算高：height = width / DAR。
 *   4) 剩余空间对半分配，得到水平/垂直黑边（letterbox / pillarbox）。
 *
 * 使用 av_rescale（int64 中间量）避免高分辨率下 32 位乘法溢出。
 * 结果写入 rect（调用方为 is->render_params.target_rect），宽高下限 1 像素。
 * 注释里 XXX 表明假设屏幕像素比为 1.0（方形显示像素）。
 */
static void calculate_display_rect(SDL_Rect *rect, /* 按样本宽高比做等比缩放并居中，结果写入目标矩形 */
                                   int scr_xleft, int scr_ytop, int scr_width, int scr_height, /* 续行：屏幕可用区原点与尺寸参数 */
                                   int pic_width, int pic_height, AVRational pic_sar) /* 续行：画面像素宽高与样本宽高比参数 */
{
/*
 * 内部逻辑：由 SAR 推导显示宽高比
 *
 * 像素宽高（pic_width/pic_height）只决定像素个数，真实形状由样本宽高比
 * 决定（例如 720x576 的 PAL DVD 用 16:9 SAR 显示为变形宽银幕）。
 */
    AVRational aspect_ratio = pic_sar; /* 以样本宽高比作为初始宽高比，缺失时后面会退化 */
    int64_t width, height, x, y; /* 用 64 位承接缩放中间量，避免大分辨率下溢出 */

    if (av_cmp_q(aspect_ratio, av_make_q(0, 1)) <= 0) /* 宽高比缺失或非正数时退化为方形像素 1:1 */
        aspect_ratio = av_make_q(1, 1); /* 默认方形像素比 */

    aspect_ratio = av_mul_q(aspect_ratio, av_make_q(pic_width, pic_height)); /* 显示宽高比等于样本宽高比乘以像素宽高之比 */

    /* XXX: we suppose the screen has a 1.0 pixel ratio */
    height = scr_height; /* 先按窗口高度铺满来估算宽度 */
    width = av_rescale(height, aspect_ratio.num, aspect_ratio.den) & ~1; /* 按比例求宽，按位与抹掉最低位以保证为偶数 */
    if (width > scr_width) { /* 算出的宽超出窗口则改以宽为基准反算高，形成上下黑边 */
        width = scr_width; /* 宽度贴合窗口宽度 */
        height = av_rescale(width, aspect_ratio.den, aspect_ratio.num) & ~1; /* 用比例倒数反算高度，同样取偶数 */
    }
    x = (scr_width - width) / 2; /* 水平方向剩余空间的一半作为左留边 */
    y = (scr_height - height) / 2; /* 垂直方向剩余空间的一半作为上留边 */
    rect->x = scr_xleft + x; /* 加上屏幕区域原点，得到绝对坐标，兼容多显示器 */
    rect->y = scr_ytop  + y; /* 加上屏幕区域原点的纵坐标 */
    rect->w = FFMAX((int)width,  1); /* 下限 1 像素，避免出现零尺寸矩形导致绘制异常 */
    rect->h = FFMAX((int)height, 1); /* 下限 1 像素 */
}

/*
 * get_sdl_pix_fmt_and_blendmode —— AV 像素格式到 SDL 纹理格式的翻译
 *
 * 两个输出：
 *   sdl_pix_fmt   SDL 侧像素格式，查表未命中则保持 SDL_PIXELFORMAT_UNKNOWN；
 *                 上层（upload_texture）遇到 UNKNOWN 会退回 ARGB8888，让
 *                 SDL 在上传时自行做像素转换。
 *   sdl_blendmode 混合模式。只有 RGBA/BGRA 四种带 alpha 通道的 32 位格式
 *                 设成 SDL_BLENDMODE_BLEND，其余（IYUV、YUYV、RGB24 等）为
 *                 SDL_BLENDMODE_NONE。带 alpha 时必须混合，否则透明区域会
 *                 直接覆盖画面，也才需要 draw_video_background 垫棋盘格。
 *
 * 表 sdl_texture_format_map 由 swscale 的 AVPixelFormat 名称与 SDL 的
 * SDL_PIXELFORMAT_* 手工一一对应（定义在本文件靠前位置），未覆盖的格式
 * 走 ARGB8888 兜底路径。
 */
static void get_sdl_pix_fmt_and_blendmode(int format, Uint32 *sdl_pix_fmt, SDL_BlendMode *sdl_blendmode) /* 把 AV 像素格式翻译成 SDL 纹理格式与混合模式 */
{
    int i; /* 查表循环下标 */
    *sdl_blendmode = SDL_BLENDMODE_NONE; /* 默认不混合，多数 YUV 与不含 alpha 的格式不需要混合 */
    *sdl_pix_fmt = SDL_PIXELFORMAT_UNKNOWN; /* 先置未知，查表命中后被覆盖；保持未知则由上层走兜底格式 */
    if (format == AV_PIX_FMT_RGB32   || /* 四种带 alpha 通道的 32 位格式，判据取自映射表前的枚举比较 */
        format == AV_PIX_FMT_RGB32_1 || /* 续行：条件表达式第二个像素格式 */
        format == AV_PIX_FMT_BGR32   || /* 续行：条件表达式第三个像素格式 */
        format == AV_PIX_FMT_BGR32_1) /* 续行：条件表达式第四个像素格式，四者任一命中即用混合模式 */
        *sdl_blendmode = SDL_BLENDMODE_BLEND; /* 启用混合，保证透明区域正确与背景合成 */
    for (i = 0; i < FF_ARRAY_ELEMS(sdl_texture_format_map); i++) { /* 遍历编译期维护的 AV 像素格式到 SDL 纹理格式映射表 */
        if (format == sdl_texture_format_map[i].format) { /* 命中目标像素格式 */
            *sdl_pix_fmt = sdl_texture_format_map[i].texture_fmt; /* 输出对应的 SDL 纹理格式 */
            return; /* 查表成功即结束，混合模式保留上面按 alpha 设定的值 */
        }
    }
}

/*
 * upload_texture —— 把一帧解码后的像素上传进 SDL 纹理
 *
 * 这是软件/GPU-accelerated SDL 渲染路径的核心一步：把 swscale 已经转换好
 * 的 AVFrame（YUV420P 或 BGRA/ARGB 等）拷进 SDL 纹理，供后续 SDL_RenderCopy
 * 绘制。Vulkan 渲染路径不经过此函数，直接提交 AVFrame。
 *
 * 参数：tex 纹理指针地址（可能是 *tex == NULL，由 realloc_texture 新建）；
 *       frame 待上传的解码帧。
 * 返回：0 成功；-1 表示纹理创建失败或 SDL 上传失败。
 *
 * 关键处理：
 *   1) 先翻译 SDL 格式与混合模式，再按帧的宽高重建纹理（尺寸/格式变了就重建）。
 *   2) IYUV（YUV420P 三平面）用 SDL_UpdateYUVTexture 分平面上传，各自带
 *      linesize 行跨距。
 *   3) 负 linesize 表示帧内存自底向上存放（常见于解码器直接输出的 bottom-up
 *      缓冲或翻转后的缓冲）。做法是把 data 指针移动到“逻辑第一行”（物理最后一行），
 *      再把跨距取负；色度平面高度用 AV_CEIL_RSHIFT(h,1) 计算（420 为半高，
 *      奇数高度向上取整）。
 *   4) 正负跨距混合出现无法用一次 SDL 调用描述，直接报错返回。
 *   5) 非 YUV 的打包/RGB 格式走 SDL_UpdateTexture 单平面路径。
 */
static int upload_texture(SDL_Texture **tex, AVFrame *frame) /* 把解码帧像素上传到 SDL 纹理，含 YUV 分平面与负跨距翻转 */
{
    int ret = 0; /* 透传 SDL 返回值 */
    Uint32 sdl_pix_fmt; /* 翻译得到的 SDL 像素格式 */
    SDL_BlendMode sdl_blendmode; /* 翻译得到的混合模式 */
    get_sdl_pix_fmt_and_blendmode(frame->format, &sdl_pix_fmt, &sdl_blendmode); /* 先做像素格式与混合模式翻译，决定后续上传分支 */
    if (realloc_texture(tex, sdl_pix_fmt == SDL_PIXELFORMAT_UNKNOWN ? SDL_PIXELFORMAT_ARGB8888 : sdl_pix_fmt, frame->width, frame->height, sdl_blendmode, 0) < 0) /* 未知格式统一按 ARGB8888 建纹理交由 SDL 转换，尺寸随帧宽高变化 */
        return -1; /* 纹理准备失败，调用方跳过本帧 */
    switch (sdl_pix_fmt) { /* 按目标格式区分 YUV 三平面与单平面两条上传路径 */
        case SDL_PIXELFORMAT_IYUV: /* IYUV 即 YUV420P 三平面路径，需要逐平面描述行跨距 */
/*
 * 内部逻辑：三平面 YUV 上传与自底向上翻转
 *
 * SDL 只接受“起始指针 + 正/负跨距”的描述方式，因此底朝上的帧需要把
 * 指针平移到物理末尾行，再传负跨距；色度平面按半高（向上取整）平移。
 */
            if (frame->linesize[0] > 0 && frame->linesize[1] > 0 && frame->linesize[2] > 0) { /* 常规自顶向下存储，三个平面跨距均为正 */
                ret = SDL_UpdateYUVTexture(*tex, NULL, frame->data[0], frame->linesize[0], /* 逐平面上传亮度与两个色度平面，各自携带数据指针与跨距 */
                                                       frame->data[1], frame->linesize[1], /* 续行：色度 U 平面指针与跨距 */
                                                       frame->data[2], frame->linesize[2]); /* 续行：色度 V 平面指针与跨距 */
            } else if (frame->linesize[0] < 0 && frame->linesize[1] < 0 && frame->linesize[2] < 0) { /* 三个平面跨距全为负，说明像素自底向上存放 */
                ret = SDL_UpdateYUVTexture(*tex, NULL, frame->data[0] + frame->linesize[0] * (frame->height                    - 1), -frame->linesize[0], /* 指针移到物理最后一行即逻辑首行，跨距取负；色度高度按向上取整的半高计算 */
                                                       frame->data[1] + frame->linesize[1] * (AV_CEIL_RSHIFT(frame->height, 1) - 1), -frame->linesize[1], /* 续行：自底向上时的 U 平面起始行与取负跨距 */
                                                       frame->data[2] + frame->linesize[2] * (AV_CEIL_RSHIFT(frame->height, 1) - 1), -frame->linesize[2]); /* 续行：自底向上时的 V 平面起始行与取负跨距 */
            } else { /* 跨距符号不一致的分支 */
                av_log(NULL, AV_LOG_ERROR, "Mixed negative and positive linesizes are not supported.\n"); /* 同一帧内跨距正负混杂无法用一次调用描述，直接报错 */
                return -1; /* 返回失败，本帧不显示 */
            }
            break; /* 结束 YUV 分支 */
        default: /* 其余打包与 RGB 格式都是单平面，走通用上传 */
/*
 * 内部逻辑：单平面（打包 YUV / RGB）上传
 *
 * 只需处理首平面跨距符号；若格式未被映射表覆盖，此处 frame 已被
 * swscale 转成 ARGB8888，SDL 侧只做一次内存拷贝。
 */
            if (frame->linesize[0] < 0) { /* 负跨距时从物理最后一行起以正跨距上传，等效于垂直翻转 */
                ret = SDL_UpdateTexture(*tex, NULL, frame->data[0] + frame->linesize[0] * (frame->height - 1), -frame->linesize[0]); /* 把指针移到物理最后一行，再以正跨距上传，等效垂直翻转后写入 */
            } else { /* 正跨距时直接从首行上传 */
                ret = SDL_UpdateTexture(*tex, NULL, frame->data[0], frame->linesize[0]); /* 常规自顶向下，从首行按正跨距上传 */
            }
            break; /* 结束单平面分支 */
    }
    return ret; /* SDL 返回值非 0 即表示上传失败 */
}

/*
 * sdl_supported_color_spaces —— 本渲染路径可接受的 YUV 色彩空间白名单
 *
 * 只有 BT.709（高清）、BT.470BG（PAL 的 BT.601）、SMPTE170M（NTSC 的
 * BT.601）三种被声明为支持。其他值（如 SMPTE240M、YCgCo、BT.2020 非恒定
 * 光强等）不在表内，需要转换的路径（例如 Vulkan 渲染器的格式/色彩空间校验、
 * 是否需要插入 swscale 转换）会据此判定。表长用 FF_ARRAY_ELEMS 遍历。
 */
static enum AVColorSpace sdl_supported_color_spaces[] = { /* 声明本渲染路径支持的 YUV 色彩空间白名单 */
    AVCOL_SPC_BT709, /* 高清 BT.709 矩阵 */
    AVCOL_SPC_BT470BG, /* PAL 体系 BT.601，即 BT.470BG */
    AVCOL_SPC_SMPTE170M, /* NTSC 体系 BT.601，即 SMPTE 170M */
}; /* 色彩空间表结束，长度由 FF_ARRAY_ELEMS 推导 */

/*
 * sdl_supported_alpha_modes —— 支持的 alpha 语义白名单
 *
 * AVALPHA_MODE_UNSPECIFIED 表示帧未声明，按惯例处理；AVALPHA_MODE_STRAIGHT
 * 是非预乘 alpha（直接通道值）。预乘 alpha（premultiplied）不在表内，因为
 * SDL 纹理混合约定使用非预乘公式，预乘数据会被算错。与上面的色彩空间表一样，
 * 供渲染后端做能力协商与是否插入转换的判断。
 */
static enum AVAlphaMode sdl_supported_alpha_modes[] = { /* 声明支持的 alpha 语义白名单 */
    AVALPHA_MODE_UNSPECIFIED, /* 帧未声明 alpha 语义，按惯例处理 */
    AVALPHA_MODE_STRAIGHT, /* 非预乘 alpha，符合 SDL 纹理混合公式 */
}; /* alpha 模式表结束 */

/*
 * set_sdl_yuv_conversion_mode —— 告诉 SDL 用哪套 YUV->RGB 矩阵
 *
 * SDL 内置三种（外加 AUTOMATIC）：JPEG(full range 0-255)、BT709、BT601。
 * 上传 IYUV/YUYV/UYVY 纹理时，颜色转换发生在 SDL/驱动侧，因此必须在
 * SDL_UpdateYUVTexture 之前把矩阵设对，否则会出现整体偏色（典型是
 * limited range 内容用 full range 矩阵导致发灰或过饱和）。
 *
 * 参数：frame 即将上传的帧；传 NULL 表示复位为 AUTOMATIC。
 * 判据：先看 color_range 是否 JPEG(full)，其次看 colorspace 是 BT709 还是
 * BT601 系（BT470BG/SMPTE170M）。非 YUV 格式不改设置。
 * 用 SDL_VERSION_ATLEAST(2,0,8) 保护：SDL_SetYUVConversionMode 自 2.0.8 才有，
 * 旧版本下整个函数体被预处理掉，等于不做任何事。
 */
static void set_sdl_yuv_conversion_mode(AVFrame *frame) /* 按帧的色彩范围与色彩空间为 SDL 选择 YUV 转 RGB 矩阵 */
{
#if SDL_VERSION_ATLEAST(2,0,8) /* 该接口自 SDL 2.0.8 起才有，旧版本整个函数体被预处理剔除 */
    SDL_YUV_CONVERSION_MODE mode = SDL_YUV_CONVERSION_AUTOMATIC; /* 默认让 SDL 自行推断转换矩阵 */
/*
 * 内部逻辑：矩阵选择优先级
 *
 * 先看 color_range（full/limited），再看 colorspace。范围信息比矩阵信息
 * 更能决定明暗表现，所以 JPEG full range 优先于色彩空间判断。
 */
    if (frame && (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUYV422 || frame->format == AV_PIX_FMT_UYVY422)) { /* 仅对 YUV 类像素格式生效，传空指针表示复位设置 */
        if (frame->color_range == AVCOL_RANGE_JPEG) /* 全范围即 full range 数据使用 JPEG 矩阵 */
            mode = SDL_YUV_CONVERSION_JPEG; /* 全范围分支赋值 */
        else if (frame->colorspace == AVCOL_SPC_BT709) /* 高清内容使用 BT.709 矩阵 */
            mode = SDL_YUV_CONVERSION_BT709; /* 高清色彩空间对应 BT.709 矩阵 */
        else if (frame->colorspace == AVCOL_SPC_BT470BG || frame->colorspace == AVCOL_SPC_SMPTE170M) /* 标清 PAL 与 NTSC 都归入 BT.601 矩阵 */
            mode = SDL_YUV_CONVERSION_BT601; /* 标清色彩空间对应 BT.601 矩阵 */
    }
    SDL_SetYUVConversionMode(mode); /* FIXME: no support for linear transfer */ /* 把矩阵应用到渲染器，注释指出不支持线性传输曲线 */
#endif /* 版本保护结束 */
}

/*
 * draw_video_background —— 为带 alpha 的视频垫一层背景
 *
 * 背景类型来自命令行/交互设置的 is->render_params.video_background_type：
 *   VIDEO_BACKGROUND_TILES 灰白棋盘格（用于观察透明区，默认）
 *   VIDEO_BACKGROUND_COLOR 用户指定的 RGBA 纯色
 *   VIDEO_BACKGROUND_NONE  不画背景，并顺手把纹理混合关掉
 *
 * 前置条件：只有当 vid_texture 当前混合模式确实是 SDL_BLENDMODE_BLEND
 * （即像素格式带 alpha，见 get_sdl_pix_fmt_and_blendmode）时才需要背景；
 * 不透明视频直接跳过，省掉一整轮填充绘制。
 *
 * 必须在 SDL_RenderCopyEx 画视频之前调用，因为 SDL_Renderer 采用画家算法，
 * 后画的覆盖先画的。棋盘格的画法是：铺底色 -> 刷全高竖条 -> 刷全宽横条 ->
 * 再用底色回刷横竖交叠的方格，从而形成交错棋盘效果；每格边长
 * VIDEO_BACKGROUND_TILE_SIZE，边缘用 FFMIN 裁到矩形内避免越界溢出。
 */
static void draw_video_background(VideoState *is) /* 为带 alpha 的视频绘制棋盘格或纯色背景，须在画视频前调用 */
{
    const int tile_size = VIDEO_BACKGROUND_TILE_SIZE; /* 棋盘格边长，编译期常量 */
    SDL_Rect *rect = &is->render_params.target_rect; /* 复用显示阶段算好的目标矩形，保证背景与画面对齐 */
    SDL_BlendMode blendMode; /* 承接查询到的纹理混合模式 */

    if (!SDL_GetTextureBlendMode(is->vid_texture, &blendMode) && blendMode == SDL_BLENDMODE_BLEND) { /* 只有视频纹理确实参与 alpha 混合时才需要垫背景 */
/*
 * 内部逻辑：按背景类型绘制
 *
 * 三种类型互斥；NONE 分支不画东西而是改变纹理混合模式，等价于“放弃
 * alpha”，比每帧填一大块纯色更省。
 */
        switch (is->render_params.video_background_type) { /* 按用户设置的背景类型分支 */
        case VIDEO_BACKGROUND_TILES: /* 棋盘格背景，先铺底再交错刷条带 */
            SDL_SetRenderDrawColor(renderer, 237, 237, 237, 255); /* 浅灰作为棋盘底色 */
            fill_rectangle(rect->x, rect->y, rect->w, rect->h); /* 整个目标区域先铺满底色 */
            SDL_SetRenderDrawColor(renderer, 222, 222, 222, 255); /* 较深灰作为条纹色 */
            for (int x = 0; x < rect->w; x += tile_size * 2) /* 每隔一格画一条贯穿上下的竖条 */
                fill_rectangle(rect->x + x, rect->y, FFMIN(tile_size, rect->w - x), rect->h); /* 用最小值裁掉超出右边缘的部分 */
            for (int y = 0; y < rect->h; y += tile_size * 2) /* 每隔一格画一条贯穿左右的横条 */
                fill_rectangle(rect->x, rect->y + y, rect->w, FFMIN(tile_size, rect->h - y)); /* 用最小值裁掉超出下边缘的部分 */
            SDL_SetRenderDrawColor(renderer, 237, 237, 237, 255); /* 换回底色，准备回刷横竖交叠的方格 */
            for (int y = 0; y < rect->h; y += tile_size * 2) { /* 按行遍历交叠格 */
                int h = FFMIN(tile_size, rect->h - y); /* 本行交叠格的实际高度，边缘裁剪 */
                for (int x = 0; x < rect->w; x += tile_size * 2) /* 按列遍历交叠格 */
                    fill_rectangle(x + rect->x, y + rect->y, FFMIN(tile_size, rect->w - x), h); /* 回刷交叠方格，形成棋盘交错效果 */
            }
            break; /* 棋盘格分支结束 */
        case VIDEO_BACKGROUND_COLOR: { /* 纯色背景分支 */
            const uint8_t *c = is->render_params.video_background_color; /* 取用户在渲染参数里配置的 RGBA 四通道颜色 */
            SDL_SetRenderDrawColor(renderer, c[0], c[1], c[2], c[3]); /* 把该颜色设为绘制颜色 */
            fill_rectangle(rect->x, rect->y, rect->w, rect->h); /* 整块目标矩形填充为纯色 */
            break; /* 纯色分支结束 */
        }
        case VIDEO_BACKGROUND_NONE: /* 不画背景分支 */
            SDL_SetTextureBlendMode(is->vid_texture, SDL_BLENDMODE_NONE); /* 顺手关闭纹理混合，让不透明视频直接覆盖下层内容 */
            break; /* 结束不画背景分支 */
        }
    }
}

/*
 * video_image_display —— 视频图像模式的主显示函数（SDL 路径）
 *
 * 由 image_display 在 show_mode 不含 SHOW_MODE_VIDEO（即真正要画画面）时调用，
 * 负责把“当前这一帧”安全地刷到窗口上。整条 SDL 渲染链：
 *   计算目标矩形 -> (Vulkan 直通 / 否则) 字幕纹理准备 -> 设置 YUV 矩阵
 *   -> 上传视频纹理 -> 垫背景 -> RenderCopyEx 画视频 -> 复位矩阵 -> 叠加字幕
 *
 * 帧来源是 frame_queue_peek_last（当前显示帧）而不是 peek_readable：本函数
 * 常被重绘事件（resize、expose、暂停）触发，帧的消费与 next 推进在
 * video_refresh 里完成，这里只负责画，因此不能取新帧、也不能推进队列。
 *
 * uploaded 标志 + flip_v：同一帧的像素只上传一次纹理；负 linesize 带来的
 * 自底向上存储记为 flip_v，绘制时用 SDL_RenderCopyEx 的垂直翻转标志纠正。
 *
 * 字幕叠加：subpq 队首字幕帧在其起始时间到达后一次性转成 BGRA 并锁纹理上传
 * （PAL8 调色板 -> BGRA 走 swscale 缓存上下文），随后按矩形映射绘制；
 * USE_ONEPASS_SUBTITLE_RENDER 决定整张拉伸还是逐矩形精确映射。
 */
static void video_image_display(VideoState *is) /* 视频图像模式主显示流程，取当前帧、准备字幕、上传并绘制 */
{
    Frame *vp; /* 当前显示的视频帧 */
    Frame *sp = NULL; /* 待叠加字幕帧，初值为空表示无字幕 */
    SDL_Rect *rect = &is->render_params.target_rect; /* 目标显示矩形，绘制与背景共用 */

    vp = frame_queue_peek_last(&is->pictq); /* 取当前显示帧而非新帧，保证重绘时画面不闪断 */
    calculate_display_rect(rect, is->xleft, is->ytop, is->width, is->height, vp->width, vp->height, vp->sar); /* 每帧按窗口尺寸与该帧宽高比重算目标矩形，实现自适应黑边 */
/*
 * 内部逻辑：Vulkan 渲染器分支
 *
 * 若启用了 Vulkan 后端，帧的上传、色彩转换与绘制都在其内部完成，
 * 此处仅传 AVFrame 与渲染参数后直接返回；SDL 纹理、背景与字幕叠加逻辑
 * 均不执行（字幕由该后端另行处理）。
 */
    if (vk_renderer) { /* 存在 Vulkan 渲染器时走独立提交路径，跳过 SDL 纹理上传 */
        vk_renderer_display(vk_renderer, vp->frame, &is->render_params); /* 直接把解码帧与渲染参数交给 Vulkan 渲染器绘制 */
        return; /* 本帧结束，SDL 相关逻辑全部跳过 */
    }

/*
 * 内部逻辑：字幕位图准备与纹理上传
 *
 * 字幕以 PAL8 调色板位图形式由解码线程产出（AVSubtitleRect）。这里按
 * 视频时间决定是否已进入显示窗口，未上传过则把每个矩形转成 BGRA 并写入
 * 字幕纹理。sp 只 peek 不 next，字幕帧的推进由 subtitle 刷新逻辑负责。
 */
    if (is->subtitle_st) { /* 仅当输入含字幕流时才考虑叠加字幕 */
        if (frame_queue_nb_remaining(&is->subpq) > 0) { /* 字幕队列有已解码帧才继续，注意用剩余数而不是取阻塞帧 */
            sp = frame_queue_peek(&is->subpq); /* 查看队首字幕帧但不消费，字幕推进由字幕刷新逻辑负责 */

            if (vp->pts >= sp->pts + ((float) sp->sub.start_display_time / 1000)) { /* 视频时间到达字幕起始显示时刻后开始叠加，偏移量单位为毫秒 */
                if (!sp->uploaded) { /* 同一字幕帧的位图只需上传一次纹理，重绘时复用 */
                    uint8_t* pixels[4]; /* 锁定纹理得到的像素指针 */
                    int pitch[4]; /* 锁定纹理得到的每行字节数 */
                    int i; /* 字幕矩形循环下标声明 */
                    if (!sp->width || !sp->height) { /* 字幕位图无尺寸时借用视频尺寸，避免零宽高导致纹理创建失败 */
                        sp->width = vp->width; /* 宽度回退 */
                        sp->height = vp->height; /* 高度回退 */
                    }
                    if (realloc_texture(&is->sub_texture, SDL_PIXELFORMAT_ARGB8888, sp->width, sp->height, SDL_BLENDMODE_BLEND, 1) < 0) /* 字幕纹理固定用 ARGB8888 加混合模式，并需透明初值清零 */
                        return; /* 纹理准备失败则本帧只画视频，直接返回 */

                    for (i = 0; i < sp->sub.num_rects; i++) { /* 逐个字幕矩形做像素转换并写入纹理 */
                        AVSubtitleRect *sub_rect = sp->sub.rects[i]; /* 取当前字幕矩形，含位图数据与调色板 */

                        sub_rect->x = av_clip(sub_rect->x, 0, sp->width ); /* 把矩形左上角横坐标夹进纹理范围，防止越界写坏纹理内存 */
                        sub_rect->y = av_clip(sub_rect->y, 0, sp->height); /* 夹纵坐标 */
                        sub_rect->w = av_clip(sub_rect->w, 0, sp->width  - sub_rect->x); /* 宽度按剩余可用宽度夹紧 */
                        sub_rect->h = av_clip(sub_rect->h, 0, sp->height - sub_rect->y); /* 高度按剩余可用高度夹紧 */

                        is->sub_convert_ctx = sws_getCachedContext(is->sub_convert_ctx, /* 复用缓存的转换上下文，把调色板位图转为 BGRA 以匹配 ARGB8888 纹理 */
                            sub_rect->w, sub_rect->h, AV_PIX_FMT_PAL8, /* 续行：输入尺寸与调色板像素格式 */
                            sub_rect->w, sub_rect->h, AV_PIX_FMT_BGRA, /* 续行：输出尺寸与目标像素格式 */
                            0, NULL, NULL, NULL); /* 续行：不使用滤镜与自定义参数 */
                        if (!is->sub_convert_ctx) { /* 上下文创建失败 */
                            av_log(NULL, AV_LOG_FATAL, "Cannot initialize the conversion context\n"); /* 输出致命级日志 */
                            return; /* 放弃本帧字幕叠加 */
                        }
                        if (!SDL_LockTexture(is->sub_texture, (SDL_Rect *)sub_rect, (void **)pixels, pitch)) { /* 只锁定该字幕矩形对应的纹理子区域，锁定区即写入目标 */
                            sws_scale(is->sub_convert_ctx, (const uint8_t * const *)sub_rect->data, sub_rect->linesize, /* 缩放转换结果直接写进纹理内存，按 SDL 给出的跨距摆放 */
                                      0, sub_rect->h, pixels, pitch); /* 续行：从第 0 行开始转换整个矩形高度，输出写入锁定区 */
                            SDL_UnlockTexture(is->sub_texture); /* 解锁并提交本矩形像素 */
                        }
                    }
                    sp->uploaded = 1; /* 标记该字幕帧已上传，避免重绘时重复转换 */
                }
            } else /* 显示时刻尚未到达 */
                sp = NULL; /* 本帧不叠加字幕，置空后续绘制分支 */
        }
    }

    set_sdl_yuv_conversion_mode(vp->frame); /* 上传前按该帧色彩范围与色彩空间设定 YUV 转换矩阵 */

/*
 * 内部逻辑：视频纹理上传（每帧一次）
 *
 * uploaded 与 flip_v 都记在 Frame 上，所以同一帧被重绘多次（resize 等）
 * 也只做一次像素拷贝。上传前必须已经设好 YUV 转换矩阵。
 */
    if (!vp->uploaded) { /* 同一帧的像素只上传一次，窗口重绘时复用已有纹理 */
        if (upload_texture(&is->vid_texture, vp->frame) < 0) { /* 执行纹理上传 */
            set_sdl_yuv_conversion_mode(NULL); /* 失败也要复位转换模式，避免污染后续绘制 */
            return; /* 上传失败，本帧不绘制 */
        }
        vp->uploaded = 1; /* 标记该视频帧像素已进纹理 */
        vp->flip_v = vp->frame->linesize[0] < 0; /* 首平面跨距为负说明像素自底向上，绘制时需要垂直翻转 */
    }

    draw_video_background(is); /* 先垫背景，保证带 alpha 的画面透明区正确合成 */
    SDL_RenderCopyEx(renderer, is->vid_texture, NULL, rect, 0, NULL, vp->flip_v ? SDL_FLIP_VERTICAL : 0); /* 把视频纹理绘到目标矩形，必要时按 flip_v 做垂直翻转 */
    set_sdl_yuv_conversion_mode(NULL); /* 复位 YUV 转换模式，避免影响后续 OSD 与字幕绘制 */
/*
 * 内部逻辑：字幕层叠加绘制
 *
 * 两种模式二选一：整张贴到目标矩形（快、实现简单）；或逐矩形把源矩形
 * 映射到按比例缩放后的目标矩形（更准，字幕不会整体拉伸变形）。
 */
    if (sp) { /* 有可叠加的字幕帧时才画字幕层 */
#if USE_ONEPASS_SUBTITLE_RENDER /* 一次绘制模式开关 */
        SDL_RenderCopy(renderer, is->sub_texture, NULL, rect); /* 整张字幕纹理拉伸到目标矩形，实现简单但非等比矩形会形变 */
#else /* 否则逐矩形精确绘制模式 */
        int i; /* 字幕矩形循环下标 */
        double xratio = (double)rect->w / (double)sp->width; /* 字幕位图坐标系到屏幕矩形的横向缩放比 */
        double yratio = (double)rect->h / (double)sp->height; /* 纵向缩放比 */
        for (i = 0; i < sp->sub.num_rects; i++) { /* 遍历每个字幕矩形 */
            SDL_Rect *sub_rect = (SDL_Rect*)sp->sub.rects[i]; /* 字幕矩形与 SDL 矩形内存布局一致，可直接强转复用为源矩形 */
            SDL_Rect target = {.x = rect.x + sub_rect->x * xratio, /* 按缩放比把源矩形映射到屏幕上的目标位置与尺寸 */
                               .y = rect.y + sub_rect->y * yratio, /* 续行：目标矩形纵坐标映射 */
                               .w = sub_rect->w * xratio, /* 续行：目标矩形宽度映射 */
                               .h = sub_rect->h * yratio}; /* 续行：目标矩形高度映射，聚合初始化结束 */
            SDL_RenderCopy(renderer, is->sub_texture, sub_rect, &target); /* 只拷贝该字幕矩形对应的纹理区域到映射后的目标矩形 */
        }
#endif
    }
}

/*
 * ===========================================================================
 * 分段 05 —— 源文件 fftools/ffplay.c 第 1096 行至第 1343 行（含两端）
 * 本段包含四个函数：
 *   1) compute_mod            —— 环形缓冲区使用的"非负取模"内联工具
 *   2) video_audio_display    —— 音频可视化绘制（WAVES 示波器波形 / RDFT 频谱）
 *   3) stream_component_close —— 关闭单独一路媒体流的解码与播放资源
 *   4) stream_close           —— 中止各线程并整体销毁 VideoState 播放上下文
 * 以下代码逐字复制自源文件（含原有注释行与空行），仅新增注释，无任何逻辑改动。
 * ===========================================================================
 */

/*
 * compute_mod：数学意义上的"地板取模"，结果恒落在 [0, b) 区间。
 *
 * C 语言的 % 是"向零截断"取模，被除数为负时结果也可能为负；而 ffplay 大量使用
 * 固定长度的环形缓冲区（如采样环形数组 sample_array，长度 SAMPLE_ARRAY_SIZE），
 * 常用"当前写指针 - 回看偏移"这种可能为负的表达式来反推历史样本下标，
 * 因此必须把结果规范到合法下标区间，否则会发生数组越界访问。
 *
 * 参数：a —— 被除数，允许为负；
 *       b —— 模数，即环形缓冲区长度，必须为正整数。
 * 返回：与 a 对 b 同余且位于 [0, b) 内的整数下标。
 * 声明为 static inline，仅在本编译单元内使用并由编译器内联展开，无函数调用开销。
 */
static inline int compute_mod(int a, int b)
{
    return a < 0 ? a%b + b : a%b; /* 负数先取模再加一个模数拉回正区间；非负数直接取模 */
}

/*
 * video_audio_display：ffplay 音频可视化的绘制入口。
 *
 * 调用关系：由主循环 refresh_video 之外的显示路径触发（源文件 1637 行处判断
 * “is->audio_st && is->show_mode != SHOW_MODE_VIDEO” 才会走到这里），
 * 每次刷新画面时把最近缓存的 PCM 采样画到 SDL 渲染窗口上，形成"波形"或"频谱"动画。
 * 显示模式枚举为 SHOW_MODE_NONE / SHOW_MODE_VIDEO / SHOW_MODE_WAVES / SHOW_MODE_RDFT，
 * 本函数内只区分两支：WAVES 走示波器波形绘制，其余（RDFT）走傅里叶频谱绘制。
 *
 * 参数：s —— 当前播放上下文 VideoState，本函数用到的关键字段：
 *         s->width / s->height        可视区域（矩形）宽高，决定绘制尺寸与 FFT 规模；
 *         s->xleft / s->ytop          可视区域左上角的屏幕坐标（居中留边后的原点）；
 *         s->sample_array             长度 SAMPLE_ARRAY_SIZE 的 int16 采样环形数组，
 *                                     由音频解码/重采样路径不断写入（s->audio_decode_frame 等）；
 *         s->sample_array_index       环形数组的下一次写入位置（写指针）；
 *         s->show_mode                本播放实例的显示模式；
 *         s->audio_tgt                重采样后的目标采样格式与声道布局（取声道数、采样率）；
 *         s->audio_write_buf_size     SDL 音频回调缓冲区中尚未被设备消费的字节数；
 *         s->real_data / s->rdft_data 频谱计算的实数输入缓冲与复数输出缓冲；
 *         s->rdft / s->rdft_fn / s->rdft_bits  傅里叶变换上下文、调用入口与当前点数指数；
 *         s->vis_texture              频谱模式下回写像素用的流式 SDL 纹理；
 *         s->xpos                     频谱模式下当前正在填充的列号（随时间右移）；
 *         s->paused / s->last_i_start 暂停时复用上一帧起点，使画面定格。
 * 返回：无。绘制结果直接提交给全局 renderer；可视化纹理申请失败时提前 return 跳过本帧。
 *
 * 整体流程分三步：
 *   ①（约 1108-1152 行）根据"此刻正在输出的样本"反推环形数组的读取起点 i_start；
 *   ②（约 1154-1184 行）WAVES 模式：逐声道把采样值映射为竖条，画出示波器波形；
 *   ③（约 1185-1247 行）RDFT 模式：对采样加窗后做实数傅里叶变换，把一个频率切面
 *      写成一列像素存入纹理并贴到屏幕，逐列滚动形成频谱瀑布图。
 */
static void video_audio_display(VideoState *s)
{
    int i, i_start, x, y1, y, ys, delay, n, nb_display_channels; /* 环形下标、绘制起点、列坐标、中线纵坐标、幅度像素数、矩形起始纵坐标、需回退的帧数、单帧采样个数、参与显示的声道数 */
    int ch, channels, h, h2; /* 当前声道号、音频声道数、单声道可用高度、波形半幅（幅度映射上限） */
    int64_t time_diff; /* 距上一次音频回调经过的微秒数，用于修正"已经播出去"的样本数 */
    int rdft_bits, nb_freq; /* 傅里叶点数以 2 为底的指数、可用的频率 bin 数量 */

    /*
     * 选取 FFT 规模：为了让频谱的一列（nb_freq 个 bin）能纵向铺满窗口高度，
     * 取满足 2^rdft_bits >= 2*height 的最小指数，即变换点数略大于窗口高度的两倍，
     * 这样实数变换有效的正频率部分（点数的一半）不小于需要绘制的像素行数。
     * 窗口高度在运行期可能被用户调整，因此每帧重新计算，点数变化时下面会重建上下文。
     */
    for (rdft_bits = 1; (1 << rdft_bits) < 2 * s->height; rdft_bits++) /* 指数逐次自增，直到变换点数不小于两倍窗口高度 */
        ; /* 空循环体：搜索过程全部写在 for 的初始化与条件表达式中 */
    nb_freq = 1 << (rdft_bits - 1); /* 实数傅里叶变换只有前半部分 bin 有独立含义，故频率数为点数的一半 */

    /* compute display index : center on currently output samples */
    /* —— 以上为源文件原有注释：计算显示起点，使画面中心对准"当前正在输出"的样本 ——
     * 本段作用：环形数组里既有已播放的过去样本也有已写入但未播放的未来样本，
     * 必须从写指针向前回退"设备缓冲区里还剩多少"，才能定位到此刻正在发声的那个样本。 */
    channels = s->audio_tgt.ch_layout.nb_channels; /* 从重采样目标声道布局取实际声道数；采样数组按声道交织存放 */
    nb_display_channels = channels; /* 默认每个声道各画一条波形/一路频谱，频谱模式稍后会收敛到最多两路 */
    if (!s->paused) { /* 非暂停：需要按当前播放进度实时推算采样起点 */
        int data_used= s->show_mode == SHOW_MODE_WAVES ? s->width : (2*nb_freq); /* 一屏所需样本数：波形模式为 width 列，频谱模式为傅里叶点数 2*nb_freq */
        n = 2 * channels; /* 一帧样本在数组中占的采样个数（int16 按 2 字节折算），用于把字节数换算成帧数 */
        delay = s->audio_write_buf_size; /* SDL 音频设备输出缓冲区中尚未消费的字节数 */
        delay /= n; /* 字节 ÷（2×声道数）= 以帧为单位的延迟，即这些字节对应多少帧样本 */

        /* to be more precise, we take into account the time spent since
           the last buffer computation */
        /* —— 以上为源文件原有注释：为更精确，还要计入自上次缓冲区计算以来流逝的时间 ——
         * 音频设备在两次回调之间持续取走样本，这段真实流逝的时间同样要折算成帧数扣除。 */
        if (audio_callback_time) { /* 全局回调时间戳非 0，说明音频回调至少执行过一次，可做时间补偿 */
            time_diff = av_gettime_relative() - audio_callback_time; /* 取距上次 SDL 音频回调经过的微秒数 */
            delay -= (time_diff * s->audio_tgt.freq) / 1000000; /* 微秒 × 采样率 ÷ 1e6 = 已被设备取走的帧数，从延迟中扣掉 */
        }

        /*
         * 再加上两屏的数据量作为安全余量，并保证延迟不小于单屏所需样本数，
         * 确保从 i_start 起向后读取时，环形数组中始终留有足够多的有效样本，
         * 不会与尚未写入的区域交叉而画出一堆垃圾。
         */
        delay += 2 * data_used; /* 预留两屏样本的安全余量 */
        if (delay < data_used) /* 下限保护：刚启动或缓冲区极小时延迟可能为负 */
            delay = data_used; /* 至少回退一屏样本，保证绘制区间落在有效数据内 */

        i_start= x = compute_mod(s->sample_array_index - delay * channels, SAMPLE_ARRAY_SIZE); /* 由写指针回退 delay 帧并用非负取模得到环形起点；同时赋给 x 作为下面波峰搜索的基准 */
        if (s->show_mode == SHOW_MODE_WAVES) { /* 波形模式：再做一次"过零点搜索"挑选稳定起点，避免波形每帧左右漂移 */
            h = INT_MIN; /* h 在此复用为"最佳过零得分"，先用 int 最小值初始化 */
            for (i = 0; i < 1000; i += channels) { /* 在最近的 1000 个采样窗口内搜索候选起点，步长为一个声道组长度 */
                int idx = (SAMPLE_ARRAY_SIZE + x - i) % SAMPLE_ARRAY_SIZE; /* 由新到旧回溯，加数组长度后取模实现环形回绕 */
                int a = s->sample_array[idx]; /* 候选点 P0（第 0 帧）的采样值 */
                int b = s->sample_array[(idx + 4 * channels) % SAMPLE_ARRAY_SIZE]; /* 候选点之后第 4 帧采样值，用于判断符号是否相反 */
                int c = s->sample_array[(idx + 5 * channels) % SAMPLE_ARRAY_SIZE]; /* 第 5 帧采样值，与 b 配对做符号翻转检测 */
                int d = s->sample_array[(idx + 9 * channels) % SAMPLE_ARRAY_SIZE]; /* 第 9 帧采样值，用于衡量这段波形的上升幅度 */
                int score = a - d; /* 得分 = 首尾采样之差，差值越大说明这段波形越陡、特征越明显 */
                if (h < score && (b ^ c) < 0) { /* 得分更优且 b 与 c 符号相反（异或结果为负）——确认存在一次过零穿越 */
                    h = score; /* 记录当前最优得分 */
                    i_start = idx; /* 把这个过零点定为波形绘制的起始下标 */
                }
            }
        }

        s->last_i_start = i_start; /* 缓存本帧起点，供暂停期间后续帧复用，使图形保持静止 */
    } else {
        i_start = s->last_i_start; /* 暂停状态：沿用暂停前最后一帧的起点，让可视化画面定格 */
    }

    /*
     * ==========================================================================
     * 第 ② 支：SHOW_MODE_WAVES —— 示波器波形绘制
     * 做法：把可视区域高度按声道数等分，每个声道在自己的带内以"中线"为对称轴，
     *       水平方向一列对应一个采样帧，把 int16 采样线性映射为像素高度 y，
     *       用 1 像素宽的实心竖条填出波形；最后用蓝色横线分隔各声道带。
     *       这一支直接用 renderer 的绘图原语（fill_rectangle），不需要纹理。
     * ==========================================================================
     */
    if (s->show_mode == SHOW_MODE_WAVES) { /* 进入波形（示波器）分支；否则进入下面的傅里叶频谱分支 */
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255); /* 波形用不透明白色绘制 */

        /* total height for one channel */
        /* —— 以上为源文件原有注释：单个声道占用的总高度 —— */
        h = s->height / nb_display_channels; /* 可视高度均分给各声道，得到每个声道波形带的高度 */
        /* graph height / 2 */
        /* —— 以上为源文件原有注释：图形高度的一半，即映射后的最大幅度像素数 —— */
        h2 = (h * 9) / 20; /* 取带高的 45% 作为最大幅度，上下各留约 5% 空白，避免波形顶到带边界 */
        for (ch = 0; ch < nb_display_channels; ch++) { /* 逐声道绘制各自的波形带 */
            i = i_start + ch; /* 跳过同帧内其它声道的采样，定位到本声道的第一个样本 */
            y1 = s->ytop + ch * h + (h / 2); /* position of center line */ /* 源文件原有注释：本声道中线所在的屏幕纵坐标 = 带起始纵坐标 + 半带高 */
            for (x = 0; x < s->width; x++) { /* 水平方向逐列扫描，一列对应一个采样帧 */
                y = (s->sample_array[i] * h2) >> 15; /* int16 值域约 ±32768，乘 h2 后右移 15 位完成线性幅度到像素的映射 */
                if (y < 0) { /* 负半周：取绝对值并从中线向上偏移，等效于绘制负方向幅度 */
                    y = -y; /* 幅度取绝对值 */
                    ys = y1 - y; /* 矩形上边界 = 中线 - 幅度，使填充区间覆盖 [中线-幅度, 中线] */
                } else {
                    ys = y1; /* 正半周：矩形上边界取中线，向下延伸 y 像素 */
                }
                fill_rectangle(s->xleft + x, ys, 1, y); /* 以 1 像素宽、y 像素高的实心矩形画出这一列波形 */
                i += channels; /* 前进到下一帧（跳过本帧其它声道的采样） */
                if (i >= SAMPLE_ARRAY_SIZE) /* 下标越过环形数组末尾 */
                    i -= SAMPLE_ARRAY_SIZE; /* 手工回绕到数组头部，实现环形读取 */
            }
        }

        SDL_SetRenderDrawColor(renderer, 0, 0, 255, 255); /* 换用蓝色绘制声道带之间的分隔线，与白色波形区分开 */

        for (ch = 1; ch < nb_display_channels; ch++) { /* 从第二个声道开始，在各声道带交界处画分隔横线 */
            y = s->ytop + ch * h; /* 分隔线纵坐标 = 第 ch 个波形带的起始位置 */
            fill_rectangle(s->xleft, y, s->width, 1); /* 画一条横贯可视区域、1 像素高的分隔线 */
        }
    } else {
        /*
         * ======================================================================
         * 第 ③ 支：SHOW_MODE_RDFT —— 傅里叶频谱（声学频谱图）绘制
         * 做法：本帧只计算"当前列"的频谱——取 2*nb_freq 个历史样本，乘抛物线窗
         *       (1-w^2) 抑制频谱泄漏后做实数傅里叶变换；再把各频率 bin 的幅度写成
         *       一列 ARGB 像素塞进 vis_texture（锁定纹理只锁这一列），最后整张贴到屏幕。
         *       列号 xpos 每帧自增，因此频谱随时间向右滚动，超出右边界后回到最左覆盖。
         * 颜色约定：红色分量来自第 0 声道能量，绿色来自第 1 声道能量，
         *           蓝色取两者平均；对幅度做了两次开方以压缩动态范围。
         * ======================================================================
         */
        int err = 0; /* 复用为傅里叶上下文初始化的错误码，0 表示成功 */
        if (realloc_texture(&s->vis_texture, SDL_PIXELFORMAT_ARGB8888, s->width, s->height, SDL_BLENDMODE_NONE, 1) < 0) /* 按需创建/重建与可视区域同尺寸的 ARGB8888 流式纹理（最后一个参数 1 表示 streaming 用途） */
            return; /* 纹理创建失败则本帧放弃绘制并返回，避免后续操作空纹理 */

        if (s->xpos >= s->width) /* 列指针已到达可视区域右边界 */
            s->xpos = 0; /* 回到最左列，频谱图开始覆盖旧的滚动内容 */
        nb_display_channels= FFMIN(nb_display_channels, 2); /* 频谱只区分左右两路，声道多于 2 时仅取前两路参与变换 */
        if (rdft_bits != s->rdft_bits) { /* 目标点数与已建立的不同（窗口高度被改变或首次进入）——需重建变换上下文与缓冲区 */
            const float rdft_scale = 1.0; /* 变换缩放因子取 1.0，即不做归一化，幅度压缩留到像素映射阶段处理 */
            av_tx_uninit(&s->rdft); /* 销毁旧的傅里叶变换上下文并将指针置空 */
            av_freep(&s->real_data); /* 释放旧的实数输入缓冲区并置空指针 */
            av_freep(&s->rdft_data); /* 释放旧的复数输出缓冲区并置空指针 */
            s->rdft_bits = rdft_bits; /* 记录新点数指数，下一帧就不会重复重建 */
            s->real_data = av_malloc_array(nb_freq, 4 *sizeof(*s->real_data)); /* 分配输入缓冲：每声道 2*nb_freq 个 float，两声道共 nb_freq*4 个元素 */
            s->rdft_data = av_malloc_array(nb_freq + 1, 2 *sizeof(*s->rdft_data)); /* 分配输出缓冲：每声道 nb_freq 个复数（多留 1 个元素作为余量与对齐） */
            err = av_tx_init(&s->rdft, &s->rdft_fn, AV_TX_FLOAT_RDFT, /* 建立新的浮点实数傅里叶变换上下文，并取出可调用函数指针 rdft_fn */
                             0, 1 << rdft_bits, &rdft_scale, 0); /* 参数续行：flags=0、变换长度 2^rdft_bits、缩放因子地址、额外选项 0 */
        }
        if (err < 0 || !s->rdft_data) { /* 变换初始化失败，或输出缓冲为空（内存不足时 av_malloc_array 返回 NULL） */
            av_log(NULL, AV_LOG_ERROR, "Failed to allocate buffers for RDFT, switching to waves display\n"); /* 记录错误日志，说明将降级为波形显示 */
            s->show_mode = SHOW_MODE_WAVES; /* 优雅降级：切换到波形模式，保证播放与可视化都不致中断 */
        } else { /* 傅里叶上下文就绪，开始真正的频谱计算与像素回填 */
            float *data_in[2]; /* 每个声道送入变换的实数输入序列指针 */
            AVComplexFloat *data[2]; /* 每个声道变换输出的复数频谱指针 */

            SDL_Rect rect = {.x = s->xpos, .y = 0, .w = 1, .h = s->height}; /* 只锁定纹理中当前这一列：宽 1 像素、高为整个可视区域 */
            uint32_t *pixels; /* 锁定后得到的像素首地址（每像素 4 字节 ARGB） */
            int pitch; /* 纹理一行的字节跨度，用于在列内上下移动像素指针 */
            for (ch = 0; ch < nb_display_channels; ch++) { /* 逐声道准备输入并执行变换 */
                data_in[ch] = s->real_data + 2 * nb_freq * ch; /* 第 ch 声道输入区起点：每声道占用 2*nb_freq 个 float */
                data[ch] = s->rdft_data + nb_freq * ch; /* 第 ch 声道复数输出区起点 */
                i = i_start + ch; /* 从第 ① 步算出的起点开始，偏移到本声道的采样位置 */
                for (x = 0; x < 2 * nb_freq; x++) { /* 填充 2*nb_freq 个输入样本，长度等于变换点数 */
                    double w = (x-nb_freq) * (1.0 / nb_freq); /* 归一化位置，范围约 [-1,1)，0 位于窗口中心 */
                    data_in[ch][x] = s->sample_array[i] * (1.0 - w * w); /* 乘抛物线窗 (1-w^2) 做加窗以抑制频谱泄漏，同时把 int16 提升为 float */
                    i += channels; /* 前进到下一帧的本声道采样 */
                    if (i >= SAMPLE_ARRAY_SIZE) /* 下标越过环形数组末尾 */
                        i -= SAMPLE_ARRAY_SIZE; /* 环形回绕，继续从数组头部读取历史样本 */
                }
                s->rdft_fn(s->rdft, data[ch], data_in[ch], sizeof(float)); /* 执行实数傅里叶变换：实数序列 -> 复数频谱数组，元素宽度 sizeof(float) */
            }
            /* Least efficient way to do this, we should of course
             * directly access it but it is more than fast enough. */
            /* —— 以上为源文件原有注释：这是效率较低的做法，本应直接操作纹理内存，
             *    但对本用途而言性能完全够用。这里通过"锁纹理 + 逐像素写"回填当前列。 */
            if (!SDL_LockTexture(s->vis_texture, &rect, (void **)&pixels, &pitch)) { /* 锁定该列像素内存，成功返回 0 并回填像素首地址与行跨度 */
                pitch >>= 2; /* 字节跨度换算为 uint32 元素个数，便于指针步长移动 */
                pixels += pitch * s->height; /* 先移到本列末尾（最后一行），下面逐行递减，使频率第 0 行落在纹理顶部 */
                for (y = 0; y < s->height; y++) { /* 自上而下遍历本列每一行，每行对应一个频率 bin */
                    double w = 1 / sqrt(nb_freq); /* 幅度归一化系数，用于抵消变换带来的点数增益 */
                    int a = sqrt(w * sqrt(data[0][y].re * data[0][y].re + data[0][y].im * data[0][y].im)); /* 第 0 声道该 bin 的模 |X|=sqrt(re^2+im^2)，再开方压缩动态范围，作为红色分量 */
                    int b = (nb_display_channels == 2 ) ? sqrt(w * hypot(data[1][y].re, data[1][y].im)) /* 双声道时用 hypot 求第 1 声道模值并同样压缩，作为绿色分量 */
                                                        : a; /* 单声道时绿色分量取与红色相同的值，使颜色不偏色（此行与上一行为同一条语句的续行） */
                    a = FFMIN(a, 255); /* 红色分量限幅到 8 位上限，防止溢出导致颜色错乱 */
                    b = FFMIN(b, 255); /* 绿色分量限幅到 8 位上限 */
                    pixels -= pitch; /* 指针上移一行，逐行反向填充本列 */
                    *pixels = (a << 16) + (b << 8) + ((a+b) >> 1); /* 组装 ARGB8888：R=左声道能量、G=右声道能量、B=两路均值，故偏红表示左声道强、偏绿表示右声道强 */
                }
                SDL_UnlockTexture(s->vis_texture); /* 解锁并提交本列像素，使其对渲染可见 */
            }
            SDL_RenderCopy(renderer, s->vis_texture, NULL, NULL); /* 把整张频谱纹理绘制到渲染目标（源矩形与目标矩形均取 NULL，即全区域映射） */
        }
        if (!s->paused) /* 仅在非暂停状态下推进列指针 */
            s->xpos++; /* 下一帧绘制右侧相邻的一列，形成随时间向右滚动的频谱图 */
    }
}

/*
 * stream_component_close：关闭（换流时拆除）单独一路媒体流占用的全部播放资源。
 *
 * 使用场景：播放过程中通过命令行/快捷键切换音频流、视频流或字幕流时，
 * stream_component_open 会先调用本函数把旧流彻底拆掉，再打开新流；
 * 播放结束前也会由 stream_close 逐路调用它。因此必须遵循
 * "先停线程 → 再放资源 → 最后清记账指针" 的顺序，避免 SDL 音频回调或
 * 解码线程访问已经释放的对象（use-after-free）。
 *
 * 参数：is —— 播放上下文 VideoState；
 *       stream_index —— 待关闭流在 AVFormatContext::streams[] 中的下标。
 * 返回：无；下标非法（<0 表示该路本未打开，或 >= nb_streams 越界）时直接返回。
 *
 * 函数体由两个 switch 组成：
 *   第一个 switch 按 codec_type 释放"重资源"：冲刷并中止解码线程、关闭 SDL 音频设备、
 *     销毁解码器、释放重采样上下文与音频缓冲、释放音频可视化用的变换资源；
 *   随后把该流的 discard 置为 AVDISCARD_ALL，让读线程不再为它入队新包；
 *   第二个 switch 只做"记账"：把对应流指针与流下标清成 NULL / -1，
 *     使同步逻辑、统计输出与界面代码统一走"该路流不存在"的分支。
 */
static void stream_component_close(VideoState *is, int stream_index)
{
    AVFormatContext *ic = is->ic; /* 缓存容器上下文，便于访问 streams[]（若已被置空则下面判断会崩溃，调用前须保证容器有效） */
    AVCodecParameters *codecpar; /* 指向待关闭流的编码参数，用于判断媒体类型 */

    if (stream_index < 0 || stream_index >= ic->nb_streams) /* 下标越界保护：负值表示该路未打开，超过总数表示非法 */
        return; /* 没有可关闭的对象，直接返回 */
    codecpar = ic->streams[stream_index]->codecpar; /* 取出该流的编码参数（其中含 codec_type 媒体类型） */

    switch (codecpar->codec_type) { /* 按媒体类型分支执行各自的资源回收 */
    case AVMEDIA_TYPE_AUDIO: /* ---------- 音频流 ---------- */
        decoder_abort(&is->auddec, &is->sampq); /* 置解码线程中止标志并冲刷采样帧队列，唤醒阻塞在队列上的音频解码线程使其尽快退出 */
        SDL_CloseAudioDevice(audio_dev); /* 关闭 SDL 音频输出设备；此后 audio_open 的回调不会再访问音频缓冲区，之后释放缓冲才安全 */
        decoder_destroy(&is->auddec); /* 销毁音频解码器上下文并 join 音频解码线程 */
        swr_free(&is->swr_ctx); /* 释放 libswresample 重采样上下文（内部会置空指针） */
        av_freep(&is->audio_buf1); /* 释放重采样后使用的中间音频缓冲区 */
        is->audio_buf1_size = 0; /* 容量清零，避免后续误用陈旧长度 */
        is->audio_buf = NULL; /* 清空当前供音频回调使用的缓冲指针（它可能指向 audio_buf1 内部或外部数据） */

        if (is->rdft) { /* 若曾为音频可视化建立过傅里叶变换上下文 */
            av_tx_uninit(&is->rdft); /* 销毁傅里叶变换上下文 */
            av_freep(&is->real_data); /* 释放频谱实数输入缓冲 */
            av_freep(&is->rdft_data); /* 释放频谱复数输出缓冲 */
            is->rdft = NULL; /* 显式置空，作为"频谱未启用/已释放"的判据（video_audio_display 依赖它） */
            is->rdft_bits = 0; /* 点数指数复位为 0，下次打开音频流时会按当前窗口高度重新建立 */
        }
        break; /* 音频分支处理完毕 */
    case AVMEDIA_TYPE_VIDEO: /* ---------- 视频流 ---------- */
        decoder_abort(&is->viddec, &is->pictq); /* 置中止标志并冲刷图像帧队列，使视频解码线程退出 */
        decoder_destroy(&is->viddec); /* 销毁视频解码器并 join 解码线程（滤镜图由 ffdecode 内部销毁，纹理由 stream_close 统一回收） */
        break; /* 视频分支处理完毕 */
    case AVMEDIA_TYPE_SUBTITLE: /* ---------- 字幕流 ---------- */
        decoder_abort(&is->subdec, &is->subpq); /* 置中止标志并冲刷字幕帧队列 */
        decoder_destroy(&is->subdec); /* 销毁字幕解码器并 join 字幕解码线程 */
        break; /* 字幕分支处理完毕 */
    default: /* 其它媒体类型（数据流、未知类型等）ffplay 不会主动打开，无需回收 */
        break; /* 空分支，仅为保持 switch 语法完整 */
    }

    ic->streams[stream_index]->discard = AVDISCARD_ALL; /* 通知解封装层该流后续数据包一律丢弃，避免读线程继续往已销毁的队列里塞包 */
    switch (codecpar->codec_type) { /* 第二次按媒体类型清理"记账字段" */
    case AVMEDIA_TYPE_AUDIO: /* 刚关闭的是音频流 */
        is->audio_st = NULL; /* 清空音频流指针 */
        is->audio_stream = -1; /* 音频流下标复位为 -1，表示当前无音频 */
        break; /* 结束音频记账清理 */
    case AVMEDIA_TYPE_VIDEO: /* 刚关闭的是视频流 */
        is->video_st = NULL; /* 清空视频流指针 */
        is->video_stream = -1; /* 视频流下标复位为 -1 */
        break; /* 结束视频记账清理 */
    case AVMEDIA_TYPE_SUBTITLE: /* 刚关闭的是字幕流 */
        is->subtitle_st = NULL; /* 清空字幕流指针 */
        is->subtitle_stream = -1; /* 字幕流下标复位为 -1 */
        break; /* 结束字幕记账清理 */
    default: /* 其它类型没有对应的记账字段需要清理 */
        break; /* 空分支 */
    }
}

/*
 * stream_close：整体销毁一个播放上下文 VideoState，是播放结束/退出时的总清理入口。
 *
 * 调用位置：紧随其后的 do_exit（正常退出、按 q 退出、出错退出都会走它），
 * 以及播放完毕后主循环的收尾流程。参数 is 由 stream_open 分配。
 * 返回：无；函数结束时 is 自身已被 av_free 释放，调用方不得再持有该指针。
 *
 * 严格的销毁顺序（顺序出错会导致访问已释放内存或线程操作空对象）：
 *   ① 置 abort_request 并等待读线程退出 —— 先切断数据来源；
 *   ② 逐路关闭音频/视频/字幕组件（停解码线程、关 SDL 音频设备、释放频谱资源）；
 *   ③ avformat_close_input 关闭容器与底层 I/O，并把 is->ic 置空；
 *   ④ 销毁三个包队列，释放队列中残留的 AVPacket；
 *   ⑤ 销毁三个帧队列，释放其中残留的 AVFrame 与字幕矩形；
 *   ⑥ 销毁读线程同步条件变量、字幕位图转换上下文、文件名字符串；
 *   ⑦ 销毁三张 SDL 纹理（频谱、视频、字幕）；
 *   ⑧ 最后释放 VideoState 结构体本身。
 *   注：SDL 窗口/renderer、全局音频设备与 SDL 子系统由 do_exit 等上层负责关闭，本函数不处理。
 */
static void stream_close(VideoState *is)
{
    /* XXX: use a special url_shutdown call to abort parse cleanly */
    /* —— 以上为源文件原有注释：TODO，希望改用专门的 url_shutdown 调用来干净地中止解析 ——
     * 目前的做法是设置 abort_request 标志，读线程在下次检查时自行退出。 */
    is->abort_request = 1; /* 全局中止标志置 1：读线程与各解码线程的循环条件都会检查它并主动跳出 */
    SDL_WaitThread(is->read_tid, NULL); /* 阻塞等待读线程真正结束并回收其线程句柄（不需要取返回状态，故传 NULL） */

    /* close each stream */
    /* —— 以上为源文件原有注释：逐路关闭各条流 —— */
    if (is->audio_stream >= 0) /* 音频流处于打开状态 */
        stream_component_close(is, is->audio_stream); /* 关闭音频组件：停解码线程、关 SDL 音频设备、释放重采样与频谱资源 */
    if (is->video_stream >= 0) /* 视频流处于打开状态 */
        stream_component_close(is, is->video_stream); /* 关闭视频组件：停视频解码线程并销毁解码器 */
    if (is->subtitle_stream >= 0) /* 字幕流处于打开状态 */
        stream_component_close(is, is->subtitle_stream); /* 关闭字幕组件：停字幕解码线程并销毁解码器 */

    avformat_close_input(&is->ic); /* 关闭解封装上下文与底层 I/O 并把 is->ic 置空；此时读线程已退出，关闭是安全的 */

    packet_queue_destroy(&is->videoq); /* 销毁视频包队列：flush 并释放队列内所有未消费的 AVPacket 及其数据缓冲 */
    packet_queue_destroy(&is->audioq); /* 销毁音频包队列 */
    packet_queue_destroy(&is->subtitleq); /* 销毁字幕包队列 */

    /* free all pictures */
    /* —— 以上为源文件原有注释：释放全部图像（即帧队列中残留的帧） —— */
    frame_queue_destroy(&is->pictq); /* 销毁视频帧队列，释放每个 Frame 槽位持有的 AVFrame */
    frame_queue_destroy(&is->sampq); /* 销毁音频采样帧队列，释放残留的音频 AVFrame */
    frame_queue_destroy(&is->subpq); /* 销毁字幕帧队列，释放残留的字幕 AVFrame 及其字幕矩形 */
    SDL_DestroyCond(is->continue_read_thread); /* 销毁读线程用于流切换与缓冲等待的条件变量（配套互斥锁由该条件对象一并管理） */
    sws_freeContext(is->sub_convert_ctx); /* 释放字幕位图像素格式转换上下文（把栅格化字幕转成 SDL 纹理数据用），传入 NULL 亦安全 */
    av_free(is->filename); /* 释放 stream_open 中 av_strdup 出来的文件名字符串 */
    if (is->vis_texture) /* 频谱可视化纹理存在（曾使用频谱显示模式） */
        SDL_DestroyTexture(is->vis_texture); /* 销毁频谱纹理，释放其后端存储 */
    if (is->vid_texture) /* 视频显示纹理存在（曾用软件解码上传帧） */
        SDL_DestroyTexture(is->vid_texture); /* 销毁视频纹理 */
    if (is->sub_texture) /* 字幕显示纹理存在（曾渲染过栅格化字幕） */
        SDL_DestroyTexture(is->sub_texture); /* 销毁字幕纹理 */
    av_free(is); /* 释放 VideoState 本体；此后该指针成为悬垂指针，调用方必须立即丢弃 */
}

/* =====================================================================
 * 区块说明：本段（源码第 1344~1626 行）覆盖 ffplay 的“收尾 + 窗口显示 +
 * 时钟体系 + 播放控制 + 音视频同步算法”五大类函数。
 * 关键数据结构 Clock（定义在本文件前面）由四元组构成：
 *   pts          —— 钟面基准值（clock base），即最近一次设钟时该钟所表示的播放位置；
 *   pts_drift    —— 设钟瞬间的“位置减真实时间”差值，即 pts - time，是外推的截距；
 *   speed        —— 该钟的走速倍率（1.0 为常速，用于倍速播放与外部时钟微调）；
 *   serial       —— 该钟所依据的数据包代际序号，队列每次 seek/flush 会自增，
 *                   用于判定“这个钟已经过期（obsolete）”。
 * 另有 paused 与 queue_serial（指向所属队列的 serial 的指针）两个辅助字段。
 * get_clock() 就是靠 pts_drift 作为截距、以真实时间为自变量、按 speed 为斜率
 * 反推出“此刻播放到哪儿了”，从而避免每帧都要重算时间。
 * ===================================================================== */

/* ---------------------------------------------------------------------
 * do_exit：整个播放器的统一退出出口。
 * 作用：按“先停业务、再毁图形、最后释放全局选项与字符串”的顺序回收所有资源，
 *       并在回收完成后直接终止进程，不返回给调用者。
 * 参数：is —— 当前播放实例；允许为 NULL（例如在尚未创建 VideoState 就失败的
 *        路径上调用），此时只走全局清理部分。
 * 返回：无（内部调用 exit(0)，函数永不返回）。
 * 并发/时序语义：调用方必须保证各解码/滤波/显示线程已经通过
 *   stream_close() 内部的退出标志与条件广播被唤醒并 join，之后才销毁
 *   renderer/window，否则会出现对已销毁 SDL 对象的访问。
 *   这里对 renderer、vk_renderer、window 三个全局对象都先判空再销毁，
 *   因为不同启动阶段可能只成功创建了其中一部分。
 * ------------------------------------------------------------------- */
static void do_exit(VideoState *is) /* 函数签名：唯一参数为播放实例，无返回值（内部直接 exit） */
{
    if (is) { /* 实例可能尚未创建（早期失败路径），需判空后再关闭 */
        stream_close(is);                                   /* 有关联实例时先关闭：唤醒并 join 各子线程、刷新并释放队列与解码器 */
    }
    if (renderer) /* SDL 渲染器可能未创建成功，判空避免销毁空指针 */
        SDL_DestroyRenderer(renderer);                      /* 销毁 SDL 2D 渲染上下文（普通硬件/软件渲染路径使用） */
    if (vk_renderer) /* Vulkan 渲染器仅在启用该后端时才存在 */
        vk_renderer_destroy(vk_renderer);                   /* 销毁 Vulkan 渲染器（本构建的可选渲染后端） */
    if (window) /* 窗口可能尚未创建，同样判空 */
        SDL_DestroyWindow(window);                          /* 销毁 SDL 窗口句柄，解除与渲染器的绑定 */
    uninit_opts();                                          /* 释放 avformat_open_input 前分配的全局编解码器/格式选项上下文 */
    for (int i = 0; i < nb_vfilters; i++) /* 遍历命令行登记的每个视频滤镜描述串 */
        av_freep(&vfilters_list[i]);                        /* 逐个释放命令行累积的视频滤镜描述串 */
    av_freep(&vfilters_list);                               /* 释放保存滤镜指针数组本身的堆内存 */
    av_freep(&video_codec_name);                            /* 释放 -vcodec 指定的解码器名字串 */
    av_freep(&audio_codec_name);                            /* 释放 -acodec 指定的解码器名字串 */
    av_freep(&subtitle_codec_name);                         /* 释放 -scodec 指定的解码器名字串 */
    av_freep(&input_filename);                              /* 释放输入文件名/URL 的副本 */
    avformat_network_deinit();                              /* 反初始化网络协议栈（Windows 上对应 WSA 清理），需与前面的 init 配对 */
    if (show_status) /* 仅当确实输出过状态行时才补换行 */
        printf("\n");                                       /* 状态行是带回车符刷新的单行输出，退出前补一个换行以免 shell 提示符粘连 */
    SDL_Quit();                                             /* 关闭 SDL 全部已启用子系统（视频、音频、定时器、事件等） */
    av_log(NULL, AV_LOG_QUIET, "%s", "");                   /* 用一条 QUIET 级空日志强制刷新 ffmpeg 日志系统的缓冲，确保之前的日志已落地 */
    exit(0);                                                /* 以成功状态码终止进程，不再执行任何上层返回逻辑 */
}

/* ---------------------------------------------------------------------
 * sigterm_handler：SIGTERM/SIGINT 等信号的简易处理函数。
 * 作用：收到终止信号时不做资源回收，直接以固定状态码结束进程，
 *       让外层脚本能把“被信号杀死”与正常退出（0）区分开。
 * 参数：sig —— 触发的信号编号，此处仅作形参，不参与决策。
 * 返回：无（exit 后不返回）。
 * 注意：信号处理上下文中只调用 async-signal-safe 允许范围内的简单操作，
 *       因此刻意不调用 do_exit()，避免在信号栈里做 SDL/线程 join 等重操作。
 * ------------------------------------------------------------------- */
static void sigterm_handler(int sig) /* 函数签名：形参为信号编号，仅作占位不参与决策 */
{
    exit(123);                                              /* 固定退出码 123，便于外部脚本识别为“被信号中止” */
}

/* ---------------------------------------------------------------------
 * set_default_window_size：为“尚未确定窗口尺寸”的场景计算默认窗口大小。
 * 作用：把视频流的原始宽高与采样宽高比（SAR）交给 calculate_display_rect()，
 *       求出在屏幕上应当实际占据的显示矩形（会做 DAR 修正与按比例缩放），
 *       再把矩形的宽高记入全局 default_width / default_height。
 * 参数：width、height —— 解码器给出的存储（coded）宽高，可能含对齐填充；
 *       sar —— 采样宽高比，为 0/1 或非法时按“像素为正方形”处理。
 * 返回：无（结果写入两个全局变量，供 video_open() 后续取用）。
 * 关系：在解码出第一帧视频、拿到真实宽高与 SAR 之后被调用一次；
 *       若用户用 -x/-y 指定过 screen_width/screen_height，则以用户值为准，
 *       未指定的那一维才参与这里的推导（另一维填 INT_MAX 表示不设上限）。
 * ------------------------------------------------------------------- */
static void set_default_window_size(int width, int height, AVRational sar) /* 函数签名：入参为解码出的存储宽高与采样宽高比 */
{
    SDL_Rect rect;                                          /* 存放计算得到的目标显示矩形（含 x/y/w/h） */
    int max_width  = screen_width  ? screen_width  : INT_MAX;  /* 命令行未指定宽度时宽度不设上限 */
    int max_height = screen_height ? screen_height : INT_MAX;  /* 命令行未指定高度时高度不设上限 */
    if (max_width == INT_MAX && max_height == INT_MAX) /* 宽高都没由命令行指定时改用 1:1 缩放策略 */
        max_height = height;                                /* 两者都没指定时，把上限固定为原始高度，等价于 1:1 不缩放 */
    calculate_display_rect(&rect, 0, 0, max_width, max_height, width, height, sar);  /* 按 SAR/DAR 等比换算出真实显示矩形 */
    default_width  = rect.w;                                /* 记录默认窗口宽度 */
    default_height = rect.h;                                /* 记录默认窗口高度 */
}

/* ---------------------------------------------------------------------
 * video_open：创建/调整输出窗口并确保渲染器与之匹配，同时把尺寸回填到实例。
 * 作用：确定本次播放窗口应该使用的宽高（命令行优先，其次默认推导值），
 *       设置窗口标题、尺寸、位置和全屏标志，最后把窗口真正显示出来。
 * 参数：is —— 播放实例，需要把最终尺寸写回 is->width / is->height，
 *        供 SDL 纹理创建与 video_display 的绘制区域计算使用。
 * 返回：固定 0（本实现不检查 SDL 返回值，历史行为如此）。
 * 关系：可能在 video_display() 里被惰性调用（首次绘制时 is->width 仍为 0），
 *       也可能在窗口尺寸变化、切换全屏等事件里被再次调用。
 * ------------------------------------------------------------------- */
static int video_open(VideoState *is) /* 函数签名：入参为播放实例，固定返回 0 */
{
    int w,h;                                                /* 最终用于窗口的宽与高 */

    w = screen_width ? screen_width : default_width;        /* 命令行 -x 优先，否则用默认推导宽度 */
    h = screen_height ? screen_height : default_height;     /* 命令行 -y 优先，否则用默认推导高度 */

    if (!window_title) /* 未指定窗口标题时才走默认策略 */
        window_title = input_filename;                      /* 未用 -window_title 指定时，退化为用输入文件名当标题 */
    SDL_SetWindowTitle(window, window_title);               /* 应用到窗口标题栏 */

    SDL_SetWindowSize(window, w, h);                        /* 调整窗口尺寸；SDL 会随之调整关联 renderer 的输出尺寸 */
    SDL_SetWindowPosition(window, screen_left, screen_top); /* 按 -left/-top 指定位置摆放窗口 */
    if (is_full_screen) /* 仅在全屏开关打开时才设置全屏属性 */
        SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);  /* 桌面级全屏（伪全屏，保留原桌面分辨率） */
    SDL_ShowWindow(window);                                 /* 让窗口从隐藏态变为可见（对应 -hide_window 的取反） */

    is->width  = w;                                         /* 回填实例宽度，驱动后续纹理/矩形计算 */
    is->height = h;                                         /* 回填实例高度 */

    return 0;                                               /* 本函数总返回成功 */
}

/* ---------------------------------------------------------------------
 * video_display：把“当前这一帧画面”呈现到屏幕上的总入口。
 * 作用：先保证窗口已就绪，再用不透明黑色清空渲染目标，然后根据 show_mode
 *       在“图像显示”与“音频可视化”之间二选一，最后一次性提交（Present）。
 * 参数：is —— 播放实例（读取 width/height、show_mode、音/视频流存在性与各帧队列）。
 * 返回：无。
 * 并发语义：只能由主线程（事件循环 video_refresh 一路下来的调用栈）调用，
 *           SDL 渲染器不是线程安全的，解码线程绝不可直接绘制。
 * ------------------------------------------------------------------- */
/* display the current picture, if any */
static void video_display(VideoState *is) /* 函数签名：入参为播放实例，无返回值 */
{
    if (!is->width) /* 宽度为 0 说明窗口尚未初始化，需先建窗口 */
        video_open(is);                                     /* 尺寸尚未确定（首帧之前）时先建窗口 */

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);         /* 设清屏色为不透明白底之外的纯黑，A=255 表示完全不透明 */
    SDL_RenderClear(renderer);                              /* 用该颜色清除整个渲染目标，避免上一帧残影 */
    if (is->audio_st && is->show_mode != SHOW_MODE_VIDEO) /* 判据：存在音频流且显示模式不是纯视频，才走音频可视化 */
        video_audio_display(is);                            /* 有音频流且显示模式不是纯视频（波形/频谱/空）时画音频可视化 */
    else if (is->video_st) /* 次选判据：存在视频流才绘制图像 */
        video_image_display(is);                            /* 否则走正常的视频帧上屏路径（从 pictq 取最新帧绘制） */
    SDL_RenderPresent(renderer);                            /* 提交这一帧的所有绘制命令并交换前后缓冲 */
}

/* ---------------------------------------------------------------------
 * get_clock：读取一个 Clock 在“此刻”所表示的播放位置（单位：秒）。
 * 作用：这是整个时钟体系的唯一取值入口，把静态的钟面基准换算成随真实时间
 *       连续推进的当前位置，是所有同步比较（A-V 差）的公共基础。
 * 参数：c —— 要读取的时钟（音频钟、视频钟或外部钟）。
 * 返回：该钟当前的 pts；若时钟已过期（serial 与队列不一致）则返回 NAN。
 * 推算原理（四元组如何被反推）：
 *   1) 代际校验：*c->queue_serial != c->serial 说明该队列发生过 seek/flush，
 *      包序号已自增，这个钟基于的是上一代数据，取值毫无意义 —— 直接返回 NAN，
 *      调用方（如同步逻辑）据此跳过同步，等新一代的帧把钟重新设置好。
 *   2) 暂停：时间不应前进，因此原样返回最后记录的 c->pts，冻结钟面。
 *   3) 运行：以设钟时刻的截距 pts_drift = pts - t0 为基准，
 *      返回 pts_drift + time - (time - last_updated) * (1.0 - speed)。
 *      展开后等价于 pts + (time - last_updated) * speed，
 *      即“设钟时的位置 + 经过的真实时间 × 走速”，speed 实现倍速播放。
 * 并发语义：只读取时钟字段，不加锁；写方（set_clock 系列）由各自的工作线程
 *           执行，读方是主线程，二者靠 serial 一致性做“快照有效性”判定，
 *           因此允许读到轻微撕裂的中间值——最坏结果只是一帧同步偏差。
 * ------------------------------------------------------------------- */
static double get_clock(Clock *c) /* 函数签名：入参为待读取的时钟，返回其当前秒级位置 */
{
    if (*c->queue_serial != c->serial) /* 判据：沿指针读队列当前代际，与钟绑定的代际比对以检测过期 */
        return NAN;                                         /* 队列代际与钟的代际不一致：时钟作废，用 NAN 表示“尚不可用” */
    if (c->paused) { /* 分支一：暂停态，钟面冻结 */
        return c->pts;                                      /* 暂停中：时间不推进，直接返回冻结的钟面值 */
    } else { /* 分支二：运行态，按真实时间与走速外推 */
        double time = av_gettime_relative() / 1000000.0;    /* 取单调递增的相对时钟（微秒）并换算成秒 */
        return c->pts_drift + time - (time - c->last_updated) * (1.0 - c->speed);  /* 截距 + 真实流逝时间 × 走速，外推当前位置 */
    }
}

/* ---------------------------------------------------------------------
 * set_clock_at：在指定时刻把时钟重新“对表”。
 * 作用：把钟面值重置为给定的 pts，并记录对表时刻与由此得到的截距 pts_drift，
 *       同时更新代际号 serial。这是唯一真正改写时钟状态的底层函数。
 * 参数：c —— 目标时钟；pts —— 新的钟面位置；serial —— 该 pts 所属包的代际；
 *       time —— 显式传入的“当前真实时间”，便于调用方复用同一时刻做精确计算。
 * 返回：无。
 * 关系：上层 set_clock() 用当前时间调用它；音频回调与视频绘制分别用它把
 *       音视频钟钉到各自刚播放的帧上。
 * ------------------------------------------------------------------- */
static void set_clock_at(Clock *c, double pts, int serial, double time) /* 函数签名：时钟、新位置、代际与显式对表时刻 */
{
    c->pts = pts;                                           /* 新的钟面基准位置 */
    c->last_updated = time;                                 /* 记录对表时刻，作为外推的起点 */
    c->pts_drift = c->pts - time;                           /* 重算截距：位置减时刻，供 get_clock 线性外推 */
    c->serial = serial;                                     /* 绑定代际号，使其与产生该 pts 的那一批包同源 */
}

/* ---------------------------------------------------------------------
 * set_clock：以“现在”为对表时刻设置时钟的便捷封装。
 * 参数：c、pts、serial 同上；时间由内部取当前值。
 * 返回：无。
 * ------------------------------------------------------------------- */
static void set_clock(Clock *c, double pts, int serial) /* 函数签名：不传时间，由内部取当前时刻 */
{
    double time = av_gettime_relative() / 1000000.0;        /* 取当前单调时间（秒）作为对表时刻 */
    set_clock_at(c, pts, serial, time);                     /* 委托底层设钟 */
}

/* ---------------------------------------------------------------------
 * set_clock_speed：改变时钟走速（倍速播放/外部钟微调）。
 * 作用：先用旧 speed 取出该钟“此刻”的连续位置，再以此位置重新对表，
 *       最后才写入新的 speed —— 顺序不可颠倒，否则会出现时间跳变。
 * 参数：c —— 目标时钟；speed —— 新走速倍率。
 * 返回：无。
 * 关键语义：serial 保持原值（不改变代际），保证变速不引起同步逻辑误判为 seek。
 * ------------------------------------------------------------------- */
static void set_clock_speed(Clock *c, double speed) /* 函数签名：入参为时钟与新走速倍率 */
{
    set_clock(c, get_clock(c), c->serial);                  /* 用旧速度换算出的当前位置重新钉钟，制造“无跳变”的锚点 */
    c->speed = speed;                                       /* 之后再切换走速，之后的外推按新斜率进行 */
}

/* ---------------------------------------------------------------------
 * init_clock：初始化一个时钟对象。
 * 作用：设定常速、非暂停，并把时钟与它所属包队列的代际号挂钩。
 * 参数：c —— 目标时钟；queue_serial —— 指向该队列 serial 字段的指针
 *       （vidclk 对应 pictq 的、audclk 对应 sampleq 的、extclk 对应 pictq 的）。
 * 返回：无。
 * 关键语义：set_clock(c, NAN, -1) 把初值置为“无意义”——pts 为 NAN 表示还没
 *       播过任何数据，serial 为 -1 与任何真实队列代际都不等，于是 get_clock
 *       会立即返回 NAN，同步逻辑在真正开播前不会误做纠正。
 * ------------------------------------------------------------------- */
static void init_clock(Clock *c, int *queue_serial) /* 函数签名：queue_serial 是该钟所属队列代际字段的地址 */
{
    c->speed = 1.0;                                         /* 默认常速播放 */
    c->paused = 0;                                          /* 默认非暂停 */
    c->queue_serial = queue_serial;                         /* 记住队列代际的来源，用于过期检测 */
    set_clock(c, NAN, -1);                                  /* 钟面置空、代际置 -1，取值将返回 NAN */
}

/* ---------------------------------------------------------------------
 * sync_clock_to_slave：把主钟 c 强制拉齐到从钟 slave。
 * 作用：只在两者偏差“大到不可信”时才校正，避免频繁抖动式对表。
 * 参数：c —— 需要被修正的时钟；slave —— 作为参考的时钟。
 * 返回：无。
 * 判据：slave 有效（非 NAN），并且 主钟无效（NAN）或 两者差的绝对值超过
 *       AV_NOSYNC_THRESHOLD（10 秒）—— 后者表示两个钟已经彻底不在同一段内容上
 *       （典型场景是刚 seek 完，一个钟已换代而另一个还停在旧内容），
 *       此时微小调整无意义，只能整体重设。
 * 典型调用：update_video_pts() 用视频钟拉齐外部钟。
 * ------------------------------------------------------------------- */
static void sync_clock_to_slave(Clock *c, Clock *slave) /* 函数签名：c 为待校正钟，slave 为参考钟 */
{
    double clock = get_clock(c);                            /* 取主钟当前位置 */
    double slave_clock = get_clock(slave);                  /* 取从钟当前位置 */
    if (!isnan(slave_clock) && (isnan(clock) || fabs(clock - slave_clock) > AV_NOSYNC_THRESHOLD)) /* 判据：从钟有效且（主钟无效 或 偏差绝对值超过 AV_NOSYNC_THRESHOLD） */
        set_clock(c, slave_clock, slave->serial);           /* 偏差超 10 秒或主钟未就绪：整体搬到从钟的位置与代际 */
}

/* ---------------------------------------------------------------------
 * get_master_sync_type：确定“实际生效”的同步主时钟类型。
 * 作用：把用户请求的 -sync 模式按当前文件的实际流情况降级为可用模式，
 *       返回值直接驱动 compute_target_delay 与 video_refresh 的同步分支。
 * 参数：is —— 播放实例（依据其 av_sync_type 与各流是否存在）。
 * 返回：AV_SYNC_VIDEO_MASTER / AV_SYNC_AUDIO_MASTER / AV_SYNC_EXTERNAL_CLOCK 之一。
 * 降级规则（音频优先的实质来源）：
 *   - 请求视频主钟：有视频流就用视频主钟，否则退回音频主钟；
 *   - 请求音频主钟（默认）：有音频流就用音频主钟，纯视频文件则退回外部钟；
 *   - 其他（显式请求外部钟）：一律用外部钟。
 * 影响：只要存在音频流，ffplay 默认让视频追音频，这正是“音画同步以音频为准”
 *       的实现点；无音频时由外部钟（自身按帧率推进）驱动节奏。
 * ------------------------------------------------------------------- */
static int get_master_sync_type(VideoState *is) { /* 函数签名：入参实例，返回实际生效的同步类型枚举值 */
    if (is->av_sync_type == AV_SYNC_VIDEO_MASTER) { /* 分支：用户请求视频主钟 */
        if (is->video_st) /* 判据：是否真的存在视频流 */
            return AV_SYNC_VIDEO_MASTER;                    /* 请求视频主钟且确有视频流：按视频为主 */
        else /* 降级分支：没有视频流 */
            return AV_SYNC_AUDIO_MASTER;                    /* 无视频流则降级为音频主钟 */
    } else if (is->av_sync_type == AV_SYNC_AUDIO_MASTER) { /* 分支：用户请求音频主钟（ffplay 默认模式） */
        if (is->audio_st) /* 判据：是否真的存在音频流 */
            return AV_SYNC_AUDIO_MASTER;                    /* 有音频流：默认模式，音频为主钟 */
        else /* 降级分支：没有音频流 */
            return AV_SYNC_EXTERNAL_CLOCK;                  /* 纯视频：降级为外部钟 */
    } else { /* 分支：用户显式请求外部钟 */
        return AV_SYNC_EXTERNAL_CLOCK;                      /* 显式 -sync=ext：始终用外部钟 */
    }
}

/* ---------------------------------------------------------------------
 * get_master_clock：按当前生效的主钟类型取出主钟的“此刻”位置。
 * 作用：为 compute_target_delay 等同步逻辑提供统一的主钟读数入口，
 *       上层无需关心到底该读 audclk / vidclk / extclk。
 * 参数：is —— 播放实例。
 * 返回：主钟当前 pts（秒）；主钟尚未就绪或已过期时为 NAN。
 * ------------------------------------------------------------------- */
/* get the current master clock value */
static double get_master_clock(VideoState *is) /* 函数签名：入参实例，返回主钟当前位置（秒） */
{
    double val;                                             /* 统一的结果变量（switch 各分支赋值后返回） */

    switch (get_master_sync_type(is)) { /* 按生效的同步类型分派到对应的钟 */
        case AV_SYNC_VIDEO_MASTER: /* 分支：视频为主钟 */
            val = get_clock(&is->vidclk);                   /* 视频为主钟：读视频钟 */
            break; /* 退出分派 */
        case AV_SYNC_AUDIO_MASTER: /* 分支：音频为主钟 */
            val = get_clock(&is->audclk);                   /* 音频为主钟：读音频钟（回调线程持续刷新） */
            break; /* 退出分派 */
        default: /* 默认分支：按外部钟处理 */
            val = get_clock(&is->extclk);                   /* 外部钟：读由视频帧推进、并随队列深度微调的钟 */
            break; /* 退出分派 */
    }
    return val;                                             /* 返回主钟位置，可能为 NAN */
}

/* ---------------------------------------------------------------------
 * check_external_clock_speed：按缓冲区填充程度微调外部钟走速。
 * 作用：外部主钟没有真实音频设备做节拍器，只能用“解码队列里还压着多少包”
 *       作为反馈量来加减速，形成简单的闭环：缓冲快空就放慢外部钟（让视频
 *       慢一点、少消耗数据），缓冲积压就加快外部钟（让视频快一点多消耗数据），
 *       从而维持解码与显示速率的平衡。
 * 参数：is —— 播放实例（读取 videoq / audioq 的包数与流是否存在）。
 * 返回：无（通过 set_clock_speed 改写 extclk.speed）。
 * 三个分支的判据与钳制：
 *   1) 任一存在的队列包数 <= EXTERNAL_CLOCK_MIN_FRAMES(2)：可能饿死，减速；
 *      用 FFMAX 钳到不低于 EXTERNAL_CLOCK_SPEED_MIN(0.900)。
 *   2) 两个队列都“不存在或包数 > EXTERNAL_CLOCK_MAX_FRAMES(10)”：明显积压，加速；
 *      用 FFMIN 钳到不高于 EXTERNAL_CLOCK_SPEED_MAX(1.010)。
 *   3) 其余（介于 2 与 10 之间的正常区间）：向 1.0 回退，
 *      表达式 speed + step * (1 - speed)/|1 - speed| 中的分式只是 ±1 符号函数，
 *      即每次以 EXTERNAL_CLOCK_SPEED_STEP(0.001) 的步长直线靠近常速，且不会越过 1.0。
 * 调用频率：由 video_refresh 在每个视频帧的时机调用，因此步长必须很小以免振荡。
 * ------------------------------------------------------------------- */
static void check_external_clock_speed(VideoState *is) { /* 函数签名：入参实例，无返回值（改写 extclk.speed） */
   if (is->video_stream >= 0 && is->videoq.nb_packets <= EXTERNAL_CLOCK_MIN_FRAMES || /* 条件一前半：有视频流且视频队列包数接近下限 */
       is->audio_stream >= 0 && is->audioq.nb_packets <= EXTERNAL_CLOCK_MIN_FRAMES) { /* 条件一后半：有音频流且音频队列包数接近下限（与前半是或关系） */
       set_clock_speed(&is->extclk, FFMAX(EXTERNAL_CLOCK_SPEED_MIN, is->extclk.speed - EXTERNAL_CLOCK_SPEED_STEP));  /* 队列接近枯竭：外部钟减速（下限 0.900），拖慢消耗 */
   } else if ((is->video_stream < 0 || is->videoq.nb_packets > EXTERNAL_CLOCK_MAX_FRAMES) && /* 条件二前半：无视频流 或 视频队列已积压超过上限 */
              (is->audio_stream < 0 || is->audioq.nb_packets > EXTERNAL_CLOCK_MAX_FRAMES)) { /* 条件二后半：无音频流 或 音频队列已积压超过上限（与前半是且关系） */
       set_clock_speed(&is->extclk, FFMIN(EXTERNAL_CLOCK_SPEED_MAX, is->extclk.speed + EXTERNAL_CLOCK_SPEED_STEP));  /* 队列明显积压：外部钟加速（上限 1.010），加快消耗 */
   } else { /* 兜底分支：队列水位处于正常区间 */
       double speed = is->extclk.speed;                     /* 缓冲正常区间：准备把走速拉回常速 */
       if (speed != 1.0) /* 判据：已是常速则无需再回拉 */
           set_clock_speed(&is->extclk, speed + EXTERNAL_CLOCK_SPEED_STEP * (1.0 - speed) / fabs(1.0 - speed));  /* 用符号函数按步长 0.001 朝 1.0 收敛，不会过冲 */
   }
}

/* ---------------------------------------------------------------------
 * stream_seek：向读线程投递一次跳转请求。
 * 作用：本函数运行在主线程（事件循环），只负责记录跳转目标并唤醒读线程，
 *       真正的 av_seek_frame、各队列 flush 与代际自增都在读线程里完成。
 * 参数：is —— 播放实例；pos —— 目标位置（时间基由 seek 目标流决定，或按字节）；
 *       rel —— 相对/绝对偏移量；by_bytes —— 非 0 表示以字节为单位定位。
 * 返回：无。
 * 并发语义：用 if (!is->seek_req) 做“同一时刻只允许一个在途请求”的简单互斥，
 *       避免主线程高频拖动进度条时覆盖掉尚未消费的目标；
 *       写完后用 SDL_CondSignal 唤醒可能正阻塞在续读条件上的读线程，
 *       让它在暂停状态下也能立刻看到 seek_req。
 * serial 与 is_paused 的作用：seek 成功后读线程会 flush 各队列，队列 serial 自增；
 *       于是所有基于旧 serial 的 Clock 在 get_clock 中被判为过期（返回 NAN），
 *       frame_queue 中的旧帧也会因 serial 不符而作废，新内容的第一帧再把钟重新钉上。
 * ------------------------------------------------------------------- */
/* seek in the stream */
static void stream_seek(VideoState *is, int64_t pos, int64_t rel, int by_bytes) /* 函数签名：目标位置、相对偏移与是否按字节定位 */
{
    if (!is->seek_req) {                                    /* 没有未完成的跳转请求才接受新请求 */
        is->seek_pos = pos;                                 /* 记录跳转目标位置 */
        is->seek_rel = rel;                                 /* 记录相对/绝对偏移量 */
        is->seek_flags &= ~AVSEEK_FLAG_BYTE;                /* 先清掉按字节定位标志，避免沿用上次的模式 */
        if (by_bytes) /* 仅当调用方要求按字节定位时置位该标志 */
            is->seek_flags |= AVSEEK_FLAG_BYTE;             /* 按需设置按字节定位（对无索引流更可靠） */
        is->seek_req = 1;                                   /* 置位请求标志，读线程下一轮循环会处理 */
        SDL_CondSignal(is->continue_read_thread);           /* 唤醒读线程，即使在暂停中也能立即响应跳转 */
    }
}

/* ---------------------------------------------------------------------
 * stream_toggle_pause：暂停/恢复的核心实现（内部函数）。
 * 作用：在两个方向上各做“补偿”，保证恢复播放后画面既不闪跳也不长时间黑住。
 * 参数：is —— 播放实例。
 * 返回：无。
 * 恢复播放（原先处于暂停）时的两步补偿：
 *   1) is->frame_timer 加上暂停所消耗的墙上时间
 *      （av_gettime_relative/1e6 - vidclk.last_updated）。frame_timer 是
 *      “本帧应当显示到的绝对时刻”，若不补偿，恢复瞬间会算出很大的负 delay，
 *      导致后续帧被连续丢弃以追赶一个虚构的落后量。
 *   2) 重置视频钟：set_clock(vidclk, get_clock(vidclk), 原 serial)。
 *      由于 vidclk.paused 仍为 1，get_clock 返回的是被冻结的 pts，
 *      用它重新对表会把 pts_drift 与 last_updated 更新为“恢复的这一刻”，
 *      随后把 paused 清零，钟就从冻结位置以常速继续走。
 *      这里的 read_pause_return != -ENOSYS 判断：若底层 demuxer 明确表示
 *      不支持暂停/续读，则不去动视频钟，避免以错误基准对表。
 *   最后统一翻转 is->paused 以及 audclk/vidclk/extclk 三个钟的 paused 标志，
 *   同时用 set_clock 把外部钟也按当前值重新钉一次，避免三个钟在暂停期间脱节。
 * 关系：外部按钮通过 toggle_pause() 调用它；step_to_next_frame 也复用其恢复分支。
 * ------------------------------------------------------------------- */
/* pause or resume the video */
static void stream_toggle_pause(VideoState *is) /* 函数签名：入参实例，无返回值 */
{
    if (is->paused) {                                       /* 当前处于暂停：本次调用表示“恢复播放”，需要先做时间补偿 */
        is->frame_timer += av_gettime_relative() / 1000000.0 - is->vidclk.last_updated;  /* 把暂停消耗的墙上时间补进帧显示时刻，防止恢复后误判为严重落后而狂丢帧 */
        if (is->read_pause_return != AVERROR(ENOSYS)) { /* 判据：底层 demuxer 明确不支持暂停/续读时不动视频钟 */
            is->vidclk.paused = 0;                          /* 底层支持暂停时才让视频钟恢复走动（若不支持则保持冻结） */
        }
        set_clock(&is->vidclk, get_clock(&is->vidclk), is->vidclk.serial);  /* 用冻结的 pts 重新对表，刷新 pts_drift/last_updated，serial 不变 */
    }
    set_clock(&is->extclk, get_clock(&is->extclk), is->extclk.serial);      /* 外部钟同样按当前值重新钉住，避免暂停期间与主钟脱节 */
    is->paused = is->audclk.paused = is->vidclk.paused = is->extclk.paused = !is->paused;  /* 一次性翻转总暂停标志与三个钟各自的暂停标志 */
}

/* ---------------------------------------------------------------------
 * toggle_pause：面向用户交互的暂停/恢复开关。
 * 作用：在内部实现之外额外清掉单步标志 step —— 因为用户显式按下暂停/播放时，
 *       不应再残留“只多播一帧”的意图。
 * 参数：is —— 播放实例。
 * 返回：无。
 * ------------------------------------------------------------------- */
static void toggle_pause(VideoState *is) /* 函数签名：入参实例，无返回值 */
{
    stream_toggle_pause(is);                                /* 执行真正的暂停/恢复与时间补偿 */
    is->step = 0;                                           /* 取消单步显示请求 */
}

/* ---------------------------------------------------------------------
 * toggle_mute：静音开关。
 * 作用：只翻转实例内的静音标志；实际的“混音时用 0.0 音量”发生在音频回调里，
 *       因此不需要在这里触碰 SDL 音频设备。
 * 参数：is —— 播放实例。
 * 返回：无。
 * ------------------------------------------------------------------- */
static void toggle_mute(VideoState *is) /* 函数签名：入参实例，无返回值 */
{
    is->muted = !is->muted;                                 /* 翻转静音标志 */
}

/* ---------------------------------------------------------------------
 * update_volume：按分贝步长增减音量。
 * 作用：SDL 的音量是 0..SDL_MIX_MAXVOLUME 的线性整数，而人耳感知近似对数，
 *       因此先换算成 dB 再加减步长，最后反对数换算回线性值。
 * 参数：is —— 播放实例；sign —— +1 增大 / -1 减小；step —— 每次变化的分贝数
 *       （对应键盘快捷键与 -vol 语义）。
 * 返回：无（结果写回 is->audio_volume，供音频回调混音时使用）。
 * 细节：当前音量为 0 时把 dB 视为 -1000（不可取 log(0)）；
 *       若反对数换算后取整结果与旧值相同（说明步长不足以跨过整数档），
 *       则退化为线性 ±1 微调，保证按键永远有可感知的响应。
 * ------------------------------------------------------------------- */
static void update_volume(VideoState *is, int sign, double step) /* 函数签名：sign 决定增减方向，step 为分贝步长 */
{
    double volume_level = is->audio_volume ? (20 * log(is->audio_volume / (double)SDL_MIX_MAXVOLUME) / log(10)) : -1000.0;  /* 线性音量转分贝；静音态按 -1000dB 处理 */
    int new_volume = lrint(SDL_MIX_MAXVOLUME * pow(10.0, (volume_level + sign * step) / 20.0));  /* 分贝加步长后再转回线性并四舍五入 */
    is->audio_volume = av_clip(is->audio_volume == new_volume ? (is->audio_volume + sign) : new_volume, 0, SDL_MIX_MAXVOLUME);  /* 步长过小时退化为 ±1 微调，并夹到合法音量区间 */
}

/* ---------------------------------------------------------------------
 * step_to_next_frame：单步前进一帧（键盘右方向键等）。
 * 作用：若当前暂停则先恢复（复用 stream_toggle_pause 的时间补偿逻辑），
 *       然后置 step=1 —— video_refresh 在显示完一帧后会看到 step 并把
 *       paused 重新设回 1，从而形成“只走一帧就停住”的效果。
 * 参数：is —— 播放实例。
 * 返回：无。
 * ------------------------------------------------------------------- */
static void step_to_next_frame(VideoState *is) /* 函数签名：入参实例，无返回值 */
{
    /* if the stream is paused unpause it, then step */
    if (is->paused) /* 仅暂停态需要先恢复，运行态直接单步 */
        stream_toggle_pause(is);                            /* 暂停态先恢复（含 frame_timer 补偿），否则无法推进 */
    is->step = 1;                                           /* 请求只再显示一帧，随后自动回到暂停 */
}

/* ---------------------------------------------------------------------
 * compute_target_delay：音视频同步算法核心 —— 决定“当前帧还要显示多久”。
 * 作用：在视频作为从端时，用视频钟与主钟的偏差来修正本帧的显示时长：
 *       视频跑得太前就缩短（甚至归零）以“跳过”帧，跑得太后就加长以“重复”帧。
 * 参数：delay —— 调用方算出的初始显示时长（通常来自 vp_duration，即下一帧 pts 差）；
 *       is —— 播放实例。
 * 返回：修正后的目标显示时长（秒）；返回 0 表示应立即显示下一帧（等于丢当前帧的等待）。
 * 各常量与判据逐一说明：
 *   AV_SYNC_THRESHOLD_MIN = 0.04 秒 / AV_SYNC_THRESHOLD_MAX = 0.1 秒
 *     —— 同步死区（允许误差）的下界与上界。实际阈值取
 *        sync_threshold = max(0.04, min(0.1, delay))，即“以本帧时长为基准，
 *        但夹在 40~100 毫秒之间”。含义是：短帧场景下用较小的固定 40ms 容差，
 *        长帧（低帧率/长间隔）场景允许按比例放宽但不超过 100ms；
 *        偏差落在 ±sync_threshold 之内则完全不做修正，避免抖动。
 *   AV_SYNC_FRAMEDUP_THRESHOLD = 0.1 秒
 *     —— 区分“如何补后面”的界限：只有当本帧本身时长已超过 100ms 时，
 *        落后才直接用 delay + diff 精确补足（因为一帧就够长，可以线性追平）；
 *        否则（帧很短）用 delay = 2 * delay，即把这一帧显示时间翻倍来“重复帧”，
 *        避免把落后一次性摊到很多帧上导致画面变慢。
 *   AV_NOSYNC_THRESHOLD = 10.0 秒
 *     —— 本函数用的是 is->max_frame_duration（默认 1 小时，遇到无效 pts 兜底值）
 *        作为“偏差是否还在同一内容范围内”的门槛；这里判 fabs(diff) < max_frame_duration，
 *        意在偏差荒谬（比如时钟换代瞬间的极端值）时干脆不同步。
 *        真正 10 秒量级的“不可同步”判定在 sync_clock_to_slave 与音频同步分支中生效。
 * 三种修正的分支含义（diff = 视频钟 - 主钟，正数表示视频落后于音频）：
 *   diff <= -sync_threshold（视频超前）：delay = max(0, delay + diff)，
 *     把超前的量从等待时间里扣掉，扣穿则归零 —— 立刻显示下一帧，即跳帧追赶。
 *   diff >= sync_threshold 且 delay > AV_SYNC_FRAMEDUP_THRESHOLD：delay = delay + diff，
 *     长帧情况下一次性补足落后的时间。
 *   diff >= sync_threshold 且 delay <= AV_SYNC_FRAMEDUP_THRESHOLD：delay = 2 * delay，
 *     短帧情况下重复显示本帧（时长翻倍）来等待主钟。
 *   其余（|diff| <= sync_threshold）：delay 原样返回，落在死区内不动作。
 * 并发语义：本函数在主线程 video_refresh 中调用，读取的 audclk 由音频回调线程
 *   持续刷新；靠 get_clock 的 serial 校验保证不会拿上一代数据来同步，
 *   并且不持锁，故同一帧内两次读主钟可能有微小不一致 —— 算法本身容忍该噪声。
 * ------------------------------------------------------------------- */
static double compute_target_delay(double delay, VideoState *is) /* 函数签名：入参为初始显示时长与实例，返回修正后的时长 */
{
    double sync_threshold, diff = 0;                        /* 实际使用的同步死区阈值，以及视频相对主钟的偏差 */

    /* update delay to follow master synchronisation source */
    if (get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER) { /* 判据：视频自身就是主钟时无需任何同步修正 */
        /* if video is slave, we try to correct big delays by
           duplicating or deleting a frame */
        diff = get_clock(&is->vidclk) - get_master_clock(is);  /* 从钟减主钟：为正表示视频落后（需要等），为负表示视频超前（需要追） */

        /* skip or repeat frame. We take into account the
           delay to compute the threshold. I still don't know
           if it is the best guess */
        sync_threshold = FFMAX(AV_SYNC_THRESHOLD_MIN, FFMIN(AV_SYNC_THRESHOLD_MAX, delay));  /* 死区夹在 0.04~0.10 秒之间，以本帧时长为中间参考 */
        if (!isnan(diff) && fabs(diff) < is->max_frame_duration) {  /* 偏差有效且未大到“不可能在同一内容上”的程度才做修正 */
            if (diff <= -sync_threshold) /* 判据一：视频超前量超过同步死区 */
                delay = FFMAX(0, delay + diff);             /* 视频超前：扣掉超前量以提前显示下一帧，最少降到 0（相当于跳帧） */
            else if (diff >= sync_threshold && delay > AV_SYNC_FRAMEDUP_THRESHOLD) /* 判据二：视频落后超过死区，且本帧时长已大于 AV_SYNC_FRAMEDUP_THRESHOLD */
                delay = delay + diff;                       /* 视频落后且本帧本身已够长（>0.1s）：直接补足全部偏差时间 */
            else if (diff >= sync_threshold) /* 判据三：视频落后超过死区，但本帧时长较短 */
                delay = 2 * delay;                          /* 视频落后但帧很短：重复显示本帧（时长翻倍）等待主钟 */
        }
    }

    av_log(NULL, AV_LOG_TRACE, "video: delay=%0.3f A-V=%f\n",  /* 跟踪级日志：打印修正后的显示时长与 A-V 偏差（取负号使正数表示音频领先） */
            delay, -diff);                                  /* 上面日志调用的两个实参续行 */

    return delay;                                           /* 返回最终的目标显示时长（秒），0 表示无需再等 */
}

/* ---------------------------------------------------------------------
 * vp_duration：求某一帧 vp 应当显示的时长。
 * 作用：用“下一帧的 pts 减本帧 pts”作为本帧的自然间隔，
 *       并对各种退化情况回退到帧自身记录的时长。
 * 参数：is —— 播放实例（提供 max_frame_duration 上限）；
 *       vp —— 当前帧；nextvp —— 队列中的下一帧。
 * 返回：本帧显示时长（秒）。
 * 判据逐条：
 *   - 两帧 serial 不同：说明它们不属于同一次 seek 之后的同一代数据（通常是
 *     队列里只剩一帧、nextvp 是复用的同一个占位元素，或刚好跨过 flush 边界），
 *     此时返回 0.0，表示这帧显示完就应停下来等新数据，而不是拿跨代 pts 去算间隔。
 *   - pts 差为 NAN、非正（乱序/重复 pts）或超过 max_frame_duration（非法巨大间隔）：
 *     同样不可信，回退返回 vp->duration（解码/滤波阶段按帧率与容器信息推算的时长）。
 *   - 其余情况返回相邻 pts 之差，最贴近真实节奏。
 * ------------------------------------------------------------------- */
static double vp_duration(VideoState *is, Frame *vp, Frame *nextvp) { /* 函数签名：本帧与下一帧，返回本帧应显示的时长 */
    if (vp->serial == nextvp->serial) {                     /* 同代数据才可以用相邻 pts 差推算时长 */
        double duration = nextvp->pts - vp->pts;            /* 自然显示间隔 = 下一帧 pts - 本帧 pts */
        if (isnan(duration) || duration <= 0 || duration > is->max_frame_duration) /* 三条不可信间隔判据：NAN、非正、超过最大帧时长上限 */
            return vp->duration;                            /* 间隔无效/非正/过大：回退用帧自带的时长 */
        else /* else 分支：间隔可信 */
            return duration;                                /* 采用相邻帧的真实间隔 */
    } else { /* else 分支：两帧不同代（跨 seek/flush） */
        return 0.0;                                         /* 跨代（serial 不同）：时长记 0，等新一轮数据 */
    }
}

/* ---------------------------------------------------------------------
 * update_video_pts：把视频钟推进到刚显示（或刚决定跳过）的这一帧。
 * 作用：先无条件设置视频钟，再让外部钟跟随视频钟 —— 因为 ffplay 中外部钟
 *       本身没有独立时间源，只能靠视频帧推进。
 * 参数：is —— 播放实例；pts —— 本帧的时间戳（跳过帧时传上一帧的 pts）；
 *       serial —— 本帧所属的代际号。
 * 返回：无。
 * 关系：由 video_refresh 在每次决定显示或跳过某帧后调用；
 *       调用完成后，compute_target_delay 下一轮取到的视频钟才会反映这一帧，
 *       形成“显示 -> 更新钟 -> 用新钟算下一帧 delay”的闭环。
 * ------------------------------------------------------------------- */
static void update_video_pts(VideoState *is, double pts, int serial) /* 函数签名：本帧位置与所属代际 */
{
    /* update current video pts */
    set_clock(&is->vidclk, pts, serial);                    /* 把视频钟钉到这一帧的位置与代际 */
    sync_clock_to_slave(&is->extclk, &is->vidclk);          /* 以视频钟校正外部钟（仅在偏差超过 AV_NOSYNC_THRESHOLD 时才动作） */
}

/* called to display each frame */
/* =========================================================================
 * video_refresh —— ffplay 的视频显示主循环（全文件最长、最复杂的函数之一）
 *
 * 【作用】由 main() 的事件循环在 SDL_WaitEventTimed 超时/被唤醒后调用，
 *         opaque 即当前流的 VideoState*。它负责：
 *         1) 外部时钟测速、频谱可视化刷新；
 *         2) 从 pictq（帧队列）中按主时钟节奏推进"该显示哪一帧"；
 *         3) 判定帧重复(frame duplication)与帧丢弃(frame drop)；
 *         4) 清理已过期的字幕矩形；
 *         5) 最终调用 video_display 真正上屏，并打印状态行。
 *
 * 【参数】opaque          —— 实际为 VideoState*，含 pictq/subpq、vidclk、frame_timer 等；
 *         remaining_time  —— 入/出参，单位秒。表示调用方本轮"还能再睡多久"。
 *                            本函数若发现当前帧尚未到显示时刻，就用 FFMIN 把该值改小，
 *                            让主循环提前醒来以精确命中 frame_timer 的到期时刻。
 *
 * 【返回】无返回值，全部通过副作用体现：推进队列、更新 is->vidclk、置 force_refresh、
 *         调用 video_display、改写 *remaining_time。
 *
 * 【与音视频同步的关系】主时钟 master clock 由 get_master_sync_type 决定
 *   （AV_SYNC_AUDIO_MASTER / AV_SYNC_EXTERNAL_CLOCK / AV_SYNC_VIDEO_MASTER）。
 *   视频侧维护 is->frame_timer，语义为"当前这一帧本应被显示出来的绝对时刻"：
 *     · 每成功显示一帧：frame_timer += delay；
 *     · delay 由 compute_target_delay(名义帧长, is) 依据"视频时钟与主时钟的偏差"
 *       加上 0.5% 的阻尼调节得到；
 *     · 若 now < frame_timer + delay → 还没到时间 → goto display，
 *       这一支就是"帧重复"：不推进队列，重复绘制上一帧；
 *     · 若已过 frame_timer + 下一帧的 duration 且允许 framedrop → frame_drops_late++
 *       并 frame_queue_next 跳过当前帧，这就是"迟到丢帧"；
 *     · seek/刷新（serial 变化）后，队列里残留的旧帧 serial 与队列 serial 不一致，
 *       直接 frame_queue_next 丢弃并把 frame_timer 重置为当前时刻。
 *   暂停(is->paused)时跳过所有时钟推进，只做显示，因此画面静止。
 *   逐帧调试(is->step)时，显示完一帧立刻 stream_toggle_pause 把自己再暂停回去。
 * ========================================================================= */
static void video_refresh(void *opaque, double *remaining_time) /* 显示主循环入口，opaque 实为 VideoState* */
{
    VideoState *is = opaque;                                     /* 把 void* 还原为本路播放状态 */
    double time;                                                 /* 通用的"当前相对时间"临时变量，单位秒 */

    Frame *sp, *sp2;                                             /* 字幕队列遍历用的两个 Frame 指针（当前项/下一项） */

    /* 分支①：非暂停 + 主时钟为外部时钟 + 实时流（如采集/直播）时，
       用真实时间校准外部时钟的播放速度，避免实时流越播越偏。 */
    if (!is->paused && get_master_sync_type(is) == AV_SYNC_EXTERNAL_CLOCK && is->realtime)
        check_external_clock_speed(is);                          /* 校正外部时钟 speed，使播放速度与真实时间对齐 */

    /* 分支②：图形显示未禁用、且当前不是纯视频模式（即波形/频谱/波形模式）、且存在音频流时，
       按 rdftspeed 的节流间隔周期性重绘音频可视化画面。 */
    if (!display_disable && is->show_mode != SHOW_MODE_VIDEO && is->audio_st) {
        time = av_gettime_relative() / 1000000.0;                 /* 取单调递增的相对时钟，换算为秒 */
        if (is->force_refresh || is->last_vis_time + rdftspeed < time) { /* 强制刷新，或距上次可视化已超过 rdftspeed */
            video_display(is);                                    /* 走统一的显示出口（内部按 show_mode 画频谱/波形） */
            is->last_vis_time = time;                             /* 记录本次可视化绘制时刻，用于下次节流判断 */
        }
        *remaining_time = FFMIN(*remaining_time, is->last_vis_time + rdftspeed - time); /* 把下次唤醒时间收紧到"下一帧可视化该画"的时刻 */
    }

    if (is->video_st) {                                            /* 只有存在视频流时才进入视频帧调度逻辑 */
retry:                                                             /* 重试标签：丢弃过期/无效帧后回到队首重新判定 */
        if (frame_queue_nb_remaining(&is->pictq) == 0) {           /* 队列里没有可显示的帧 */
            // nothing to do, no picture to display in the queue
        } else {                                                   /* 有帧可处理：下面做完整的同步判定 */
            double last_duration, duration, delay;                 /* 名义帧长 / 到下一帧的时长 / 同步后的目标延时 */
            Frame *vp, *lastvp;                                    /* 待显示帧 / 上一帧（用于求名义帧长） */

            /* dequeue the picture */
            lastvp = frame_queue_peek_last(&is->pictq);            /* 取上一帧（不弹出），rindex 处即刚显示过的那帧 */
            vp = frame_queue_peek(&is->pictq);                     /* 取下一个候选帧（不弹出），windex-rindex 位置 */

            /* 分支③：serial（代际号）不匹配 —— 说明 seek/刷新后队列里残留的是"上一条时间线"的帧，
               必须直接丢弃并 retry，绝不能显示，否则会出现 seek 后花屏/回跳。 */
            if (vp->serial != is->videoq.serial) {
                frame_queue_next(&is->pictq);                      /* 弹出这个过期代际的帧 */
                goto retry;                                        /* 重新取队首帧再判定 */
            }

            /* 分支④：lastvp 与 vp 的 serial 不同 → 刚跨过 seek 边界（首帧/被 stall 打断后的首帧），
               把 frame_timer 重新锚定到"现在"，避免用旧时间线算出巨大 delay 或疯狂丢帧。 */
            if (lastvp->serial != vp->serial)
                is->frame_timer = av_gettime_relative() / 1000000.0; /* seek 后重新锚定帧节拍基准 */

            /* 分支⑤：暂停状态不做任何时钟推进与队列推进，直接去显示（保持当前画面静止） */
            if (is->paused)
                goto display;                                      /* 跳过同步计算，只做绘制 */

            /* compute nominal last_duration */
            last_duration = vp_duration(is, lastvp, vp);           /* 名义帧长：优先用 lastvp->duration，否则用 pts 差 */
            delay = compute_target_delay(last_duration, is);       /* 结合主时钟偏差算出本帧真正的显示延时（含阻尼调速） */

            time= av_gettime_relative()/1000000.0;                 /* 取当前相对时间，用于与 frame_timer 比较 */
            /* 分支⑥：帧重复(frame duplication) —— 还没到该帧的显示时刻。
               不推进队列，只把 remaining_time 收紧到"还差多少秒"，goto display 重复绘制上一帧。 */
            if (time < is->frame_timer + delay) {
                *remaining_time = FFMIN(is->frame_timer + delay - time, *remaining_time); /* 告知主循环还需等待的剩余时间 */
                goto display;                                      /* 本轮不消费帧，直接去绘制（画面看起来"多显示了一会儿"） */
            }

            is->frame_timer += delay;                              /* 到点了：把节拍基准向前推进一个 delay，实现匀速播放 */
            if (delay > 0 && time - is->frame_timer > AV_SYNC_THRESHOLD_MAX)
                is->frame_timer = time;                            /* 落后超过同步阈值上限 → 重新追平到当前时刻，防止 frame_timer 越落越远 */

            SDL_LockMutex(is->pictq.mutex);                        /* 帧队列互斥锁：视频时钟与队列读取需保持一致性 */
            if (!isnan(vp->pts))                                   /* pts 有效（非 NaN）才更新视频时钟 */
                update_video_pts(is, vp->pts, vp->serial);         /* 把 vidclk 设为该帧 pts，供字幕/状态行/同步比较使用 */
            SDL_UnlockMutex(is->pictq.mutex);                      /* 解锁帧队列 */

            /* 分支⑦：迟到丢帧(late frame drop)。存在"下下帧"时，用 vp→nextvp 的时长作为本帧应占用的时间；
               若已过 frame_timer+duration 且开启了 framedrop（固定丢帧数>0，或主时钟不是视频主时钟），
               则本帧已不可能按时显示，直接计数并弹出，retry 处理下一帧。
               is->step（逐帧模式）下永不丢帧。 */
            if (frame_queue_nb_remaining(&is->pictq) > 1) {
                Frame *nextvp = frame_queue_peek_next(&is->pictq); /* 窥探 vp 之后的那一帧 */
                duration = vp_duration(is, vp, nextvp);            /* 本帧应持续的名义时长 */
                if(!is->step && (framedrop>0 || (framedrop && get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER)) && time > is->frame_timer + duration){ /* 允许丢帧且确实已超时 */
                    is->frame_drops_late++;                        /* 统计"迟到丢帧"次数，状态行 fd= 会显示 */
                    frame_queue_next(&is->pictq);                  /* 弹出当前帧，跳过它 */
                    goto retry;                                    /* 重新评估新队首帧 */
                }
            }

            /* 分支⑧：字幕队列清理。以视频时钟 vidclk.pts 为基准，把"显示结束时间已过"的字幕帧移除；
               若字幕纹理已上传到 GPU(uploaded)，需先把对应矩形区域清零，否则旧字幕会残留在屏幕上。
               判定条件三选一：serial 不一致（seek 后的旧字幕）／本条结束时刻已过／下一条的开始时刻已过（提前让位）。 */
            if (is->subtitle_st) {
                while (frame_queue_nb_remaining(&is->subpq) > 0) { /* 从队首开始连续清理所有已过期字幕 */
                    sp = frame_queue_peek(&is->subpq);             /* 当前字幕帧 */

                    if (frame_queue_nb_remaining(&is->subpq) > 1)  /* 是否还有下一条字幕 */
                        sp2 = frame_queue_peek_next(&is->subpq);   /* 有则取下一条，用于判断"下一条是否该出现" */
                    else
                        sp2 = NULL;                                /* 没有下一条则置空，后续条件自动短路 */

                    if (sp->serial != is->subtitleq.serial
                            || (is->vidclk.pts > (sp->pts + ((float) sp->sub.end_display_time / 1000)))
                            || (sp2 && is->vidclk.pts > (sp2->pts + ((float) sp2->sub.start_display_time / 1000))))
                    {                                              /* 三种过期情形之一成立则移除当前字幕 */
                        if (sp->uploaded) {                        /* 该字幕已上传为纹理 → 需要主动擦除 */
                            int i;                                 /* 字幕矩形遍历下标 */
                            for (i = 0; i < sp->sub.num_rects; i++) { /* 逐条子矩形擦除 */
                                AVSubtitleRect *sub_rect = sp->sub.rects[i]; /* 取第 i 个字幕矩形（含位置与位图） */
                                uint8_t *pixels;                   /* 锁定后得到的像素首地址 */
                                int pitch, j;                      /* 一行字节跨度 / 行下标 */

                                if (!SDL_LockTexture(is->sub_texture, (SDL_Rect *)sub_rect, (void **)&pixels, &pitch)) { /* 成功锁定该矩形对应的纹理区域 */
                                    for (j = 0; j < sub_rect->h; j++, pixels += pitch) /* 逐行推进到下一行首 */
                                        memset(pixels, 0, sub_rect->w << 2);           /* 按 4 字节/像素清零（透明黑），抹掉旧字幕 */
                                    SDL_UnlockTexture(is->sub_texture);               /* 解锁并提交纹理修改 */
                                }
                            }
                        }
                        frame_queue_next(&is->subpq);              /* 弹出这条已过期的字幕 */
                    } else {
                        break;                                     /* 当前字幕仍在显示期内，停止清理 */
                    }
                }
            }

            frame_queue_next(&is->pictq);                          /* 正常路径：本帧已消费，队列向前推进一格 */
            is->force_refresh = 1;                                 /* 请求本轮必须重绘画面 */

            if (is->step && !is->paused)                           /* 逐帧步进模式：显示完这一帧后自动重新暂停 */
                stream_toggle_pause(is);                           /* 切回暂停，实现"按一次走一帧" */
        }
display:
        /* display picture */
        if (!display_disable && is->force_refresh && is->show_mode == SHOW_MODE_VIDEO && is->pictq.rindex_shown)
            video_display(is);                                     /* 满足条件才真正绘制：未禁用显示、被要求刷新、视频模式、且队列已有首帧被显示过 */
    }
    is->force_refresh = 0;                                         /* 本轮刷新需求已消耗，复位标志 */
    if (show_status) {                                             /* 命令行要求显示状态行（-show_status） */
        AVBPrint buf;                                              /* 动态字符串缓冲区，用于拼装状态行 */
        static int64_t last_time;                                  /* 上次打印时刻（静态，限流用，初值 0） */
        int64_t cur_time;                                          /* 本次进入时的相对时间，单位微秒 */
        int aqsize, vqsize, sqsize;                                /* 音频包队列/视频包队列/字幕包队列的字节数 */
        double av_diff;                                            /* 音视频时钟差，单位秒 */

        cur_time = av_gettime_relative();                          /* 取当前相对时间（微秒） */
        if (!last_time || (cur_time - last_time) >= 30000) {       /* 首次或距上次打印≥30ms 才刷新，避免刷屏 */
            aqsize = 0;                                            /* 无音频流时保持 0 */
            vqsize = 0;                                            /* 无视频流时保持 0 */
            sqsize = 0;                                            /* 无字幕流时保持 0 */
            if (is->audio_st)                                      /* 存在音频流 */
                aqsize = is->audioq.size;                          /* 读取音频包队列已缓存字节数 */
            if (is->video_st)                                      /* 存在视频流 */
                vqsize = is->videoq.size;                          /* 读取视频包队列已缓存字节数 */
            if (is->subtitle_st)                                   /* 存在字幕流 */
                sqsize = is->subtitleq.size;                       /* 读取字幕包队列已缓存字节数 */
            av_diff = 0;                                           /* 默认无差值 */
            if (is->audio_st && is->video_st)                      /* 音、视频都有：直接比较两个时钟 */
                av_diff = get_clock(&is->audclk) - get_clock(&is->vidclk); /* 正数=音频领先（视频落后） */
            else if (is->video_st)                                 /* 只有视频：主时钟减视频时钟 */
                av_diff = get_master_clock(is) - get_clock(&is->vidclk);   /* 此时主时钟可能是外部/视频自身 */
            else if (is->audio_st)                                 /* 只有音频：主时钟减音频时钟 */
                av_diff = get_master_clock(is) - get_clock(&is->audclk);   /* 通常应为 0（音频即主时钟） */

            av_bprint_init(&buf, 0, AV_BPRINT_SIZE_AUTOMATIC);     /* 初始化动态缓冲区（自动增长） */
            av_bprintf(&buf,
                      "%7.2f %s:%7.3f fd=%4d aq=%5dKB vq=%5dKB sq=%5dB \r", /* 状态行格式：主时钟/偏差类型/偏差/丢帧数/三个队列缓存量 */
                      get_master_clock(is),                        /* 第 1 项：当前主时钟位置（秒） */
                      (is->audio_st && is->video_st) ? "A-V" : (is->video_st ? "M-V" : (is->audio_st ? "M-A" : "   ")), /* 第 2 项：偏差类型标记 A-V / M-V / M-A */
                      av_diff,                                     /* 第 3 项：音视频时钟差（秒） */
                      is->frame_drops_early + is->frame_drops_late, /* 第 4 项：早丢+晚丢的总丢帧数 */
                      aqsize / 1024,                               /* 第 5 项：音频包队列大小（KB） */
                      vqsize / 1024,                               /* 第 6 项：视频包队列大小（KB） */
                      sqsize);                                     /* 第 7 项：字幕包队列大小（字节） */

            if (show_status == 1 && AV_LOG_INFO > av_log_get_level()) /* show_status=1 且日志级别低于 INFO：自己直接写 stderr */
                fprintf(stderr, "%s", buf.str);                    /* 用 \r 单行覆盖式打印状态 */
            else
                av_log(NULL, AV_LOG_INFO, "%s", buf.str);          /* 否则交给 ffmpeg 日志系统输出 */

            fflush(stderr);                                        /* 立即刷新，保证状态行及时可见 */
            av_bprint_finalize(&buf, NULL);                        /* 释放动态缓冲区（NULL 表示不保留字符串所有权） */

            last_time = cur_time;                                  /* 记录本次打印时刻用于下次限流 */
        }
    }
}

/* =========================================================================
 * queue_picture —— 把一帧解码/滤镜后的视频帧挂入视频帧队列 pictq
 *
 * 【作用】视频解码线程 decode_video 每得到一帧就调用本函数：从 pictq 拿到一个
 *         可写槽位，把帧的几何信息与时间信息（pts/duration/pos/serial）写入，
 *         再用 av_frame_move_ref 零拷贝地把帧所有权转移进队列，最后 push 使
 *         video_refresh 可见。serial 是"代际号"，video_refresh 靠它识别 seek 前的旧帧。
 * 【参数】is        —— 目标流状态；
 *         src_frame —— 待入队的解码帧（调用后其引用被移走，变为空帧）；
 *         pts       —— 该帧显示时间戳，单位秒（已由 time_base 换算）；
 *         duration  —— 该帧应显示的时长，单位秒（用于名义帧长计算）；
 *         pos       —— 对应包在输入流中的字节偏移，供 -seek 回到文件起点的逻辑参考；
 *         serial    —— 本次解码所属的代际号（来自 is->viddec.pkt_serial）。
 * 【返回】0 成功；-1 表示队列写满且线程被中断（frame_queue_peek_writable 返回 NULL）。
 * 【同步意义】duration/pts 的准确性直接决定 video_refresh 的 frame_timer 推进节奏。
 * ========================================================================= */
static int queue_picture(VideoState *is, AVFrame *src_frame, double pts, double duration, int64_t pos, int serial) /* 入队一帧并附带时间戳与代际号 */
{
    Frame *vp;                                                     /* 指向 pictq 中分配到的可写槽位 */

#if defined(DEBUG_SYNC)                                            /* 仅编译期定义 DEBUG_SYNC 时编入调试打印 */
    printf("frame_type=%c pts=%0.3f\n",
           av_get_picture_type_char(src_frame->pict_type), pts);   /* 打印帧类型(I/P/B)与 pts，便于人工核对同步 */
#endif

    if (!(vp = frame_queue_peek_writable(&is->pictq)))             /* 取可写槽；队列满时阻塞等待，被中断则返回 NULL */
        return -1;                                                 /* 失败上抛，调用方据此退出解码循环 */

    vp->sar = src_frame->sample_aspect_ratio;                      /* 记录采样宽高比，显示时据此还原视觉宽高 */
    vp->uploaded = 0;                                              /* 纹理尚未上传，video_image_display 首次绘制时再上传 */

    vp->width = src_frame->width;                                  /* 帧宽（像素） */
    vp->height = src_frame->height;                                /* 帧高（像素） */
    vp->format = src_frame->format;                                /* 像素格式 AVPixelFormat，决定纹理创建方式 */

    vp->pts = pts;                                                 /* 显示时间戳（秒） */
    vp->duration = duration;                                       /* 名义显示时长（秒） */
    vp->pos = pos;                                                 /* 输入流字节偏移 */
    vp->serial = serial;                                           /* 代际号，seek 后用于剔除旧帧 */

    set_default_window_size(vp->width, vp->height, vp->sar);       /* 若窗口尺寸尚未确定，按本帧宽高与 SAR 设定默认窗口大小 */

    av_frame_move_ref(vp->frame, src_frame);                       /* 零拷贝转移帧引用（src_frame 被清空） */
    frame_queue_push(&is->pictq);                                  /* 提交槽位，windex 前移并唤醒等待的消费者 */
    return 0;                                                      /* 入队成功 */
}

/* =========================================================================
 * get_video_frame —— 从视频解码器取一帧，并在此处做"提前丢帧(early drop)"判定
 *
 * 【作用】decode_video 的取帧封装：调用 decoder_decode_frame 完成 send/receive
 *         循环（内部已包含滤镜图过滤，因此这里拿到的是"滤镜之后"的帧），
 *         随后计算该帧与主时钟的偏差；若视频明显超前主时钟（说明解码跑得太快、
 *         画面已经领先声音），就直接丢弃这一帧而不送入 pictq，记为 frame_drops_early。
 *         注意：frame_timer / video_current_pts 的实际推进在 video_refresh 一侧完成，
 *         本函数只负责 pts 换算与丢帧决策（dpts 即"该帧的名义 pts"，秒）。
 * 【参数】is    —— 视频流状态（含 viddec、video_st、vidclk、videoq）；
 *         frame —— 输出参数，成功时被填充为解码+滤镜后的帧。
 * 【返回】>0 得到可用帧；0 表示帧被提前丢弃或解码器暂无输出；<0 出错。
 * 【同步意义】这是"超前丢帧"的唯一入口，与 video_refresh 中的"迟到丢帧"配对，
 *             共同保证解码速度不会把画面甩到音频前面。
 * ========================================================================= */
static int get_video_frame(VideoState *is, AVFrame *frame)         /* 取一帧解码结果并决定是否提前丢弃 */
{
    int got_picture;                                               /* >0 表示确实拿到一帧 */

    if ((got_picture = decoder_decode_frame(&is->viddec, frame, NULL)) < 0) /* 送包/收帧（NULL 表示视频侧不做字幕转换） */
        return -1;                                                 /* 解码出错，通知解码线程退出 */

    if (got_picture) {                                             /* 有帧时才做 pts 换算与丢帧判定 */
        double dpts = NAN;                                         /* 帧的显示时间戳（秒），默认 NaN 表示未知 */

        if (frame->pts != AV_NOPTS_VALUE)                          /* 时间戳有效 */
            dpts = av_q2d(is->video_st->time_base) * frame->pts;   /* 由流 time_base 把整数 pts 换算为秒 */

        frame->sample_aspect_ratio = av_guess_sample_aspect_ratio(is->ic, is->video_st, frame); /* 按容器/流/帧三级优先级推断 SAR，供显示端还原比例 */

        /* 提前丢帧条件：启用 framedrop（固定值>0，或 auto 模式且主时钟不是视频自己）。 */
        if (framedrop>0 || (framedrop && get_master_sync_type(is) != AV_SYNC_VIDEO_MASTER)) {
            if (frame->pts != AV_NOPTS_VALUE) {                    /* 没有时间戳的帧无法判断超前，一律保留 */
                double diff = dpts - get_master_clock(is);         /* 正=画面超前主时钟；负=画面落后 */
                if (!isnan(diff) && fabs(diff) < AV_NOSYNC_THRESHOLD && /* 偏差在"认为仍同步"的范围内，否则视为 seek 不做丢帧 */
                    diff - is->frame_last_filter_delay < 0 &&      /* 扣除滤镜引入延时后仍为负 → 画面确实超前 */
                    is->viddec.pkt_serial == is->vidclk.serial &&  /* 代际一致，排除 seek 期间的错帧 */
                    is->videoq.nb_packets) {                       /* 队列里还有包，说明不是"结尾空转" */
                    is->frame_drops_early++;                       /* 统计提前丢帧次数（状态行 fd= 可见） */
                    av_frame_unref(frame);                         /* 释放这帧，等于"解出来但不上屏" */
                    got_picture = 0;                               /* 报告"没拿到帧"，decode_video 便不会调用 queue_picture */
                }
            }
        }
    }

    return got_picture;                                            /* 返回取帧结果（0 表示被丢弃或暂无输出） */
}

/* =========================================================================
 * configure_filtergraph —— 把 source 与 sink 之间按用户字符串搭好并配置滤镜图
 *
 * 【作用】ffplay 的视频/音频滤镜通用装配函数：
 *         · 若传入 filtergraph 字符串（如 -vf scale=640:-2），先用
 *           avfilter_graph_parse_ptr 解析，并把链路的未联接端点用
 *           名为 "in" 的 outputs 与名为 "out" 的 inputs 与我们的
 *           abuffer/buffer src 及 abuffersink/buffersink 对接；
 *         · 若字符串为空（未指定滤镜），则直接把 source 输出 pad0 与
 *           sink 输入 pad0 相连，得到一条最小直通链路；
 *         · 随后把"本次新建的滤镜"整体前移到 graph->filters 数组头部，
 *           这样后续再次 reconfigure（例如帧尺寸/格式变化后重建）时，
 *           自定义滤镜的输入端会先被合并处理，避免重复挂接顺序错乱；
 *         · 最后 avfilter_graph_config 完成链路校验与格式协商。
 * 【参数】graph       —— 目标滤镜图（已含 source/sink 两个节点）；
 *         filtergraph —— 用户滤镜描述串，可为 NULL；
 *         source_ctx  —— 图输入节点（buffer/abuffer src）；
 *         sink_ctx    —— 图输出节点（buffersink/abuffersink）。
 * 【返回】0 成功；负值为 AVERROR（ENOMEM / 解析失败 / 配置失败）。
 * 【注意】goto fail 之后统一释放 inout 结构，ret 在 filtergraph 为 NULL 且
 *         链接成功时由 avfilter_link 赋值，不存在未初始化使用路径。
 * ========================================================================= */
static int configure_filtergraph(AVFilterGraph *graph, const char *filtergraph,
                                 AVFilterContext *source_ctx, AVFilterContext *sink_ctx) /* 解析/建链并配置整张滤镜图 */
{
    int ret, i;                                                    /* 返回值 / 交换滤镜用的循环下标 */
    int nb_filters = graph->nb_filters;                            /* 记录进入时已有的滤镜数（即 source+sink），用于区分"新增"部分 */
    AVFilterInOut *outputs = NULL, *inputs = NULL;                  /* 解析器用的未联接输入/输出端点链表 */

    if (filtergraph) {                                             /* 用户给了滤镜描述串 → 走解析路径 */
        outputs = avfilter_inout_alloc();                          /* 分配代表"in"端点的 inout 结构 */
        inputs  = avfilter_inout_alloc();                          /* 分配代表"out"端点的 inout 结构 */
        if (!outputs || !inputs) {                                 /* 任一分配失败 */
            ret = AVERROR(ENOMEM);                                 /* 记录内存不足 */
            goto fail;                                             /* 跳到统一清理 */
        }

        outputs->name       = av_strdup("in");                     /* 端点名 "in"，与串中隐式输入端匹配 */
        outputs->filter_ctx = source_ctx;                          /* 绑定到图的输入节点（buffer src） */
        outputs->pad_idx    = 0;                                   /* 使用该节点的第 0 个输出 pad */
        outputs->next       = NULL;                                /* 单元素链表 */

        inputs->name        = av_strdup("out");                    /* 端点名 "out"，与串中隐式输出端匹配 */
        inputs->filter_ctx  = sink_ctx;                            /* 绑定到图的输出节点（buffersink） */
        inputs->pad_idx     = 0;                                   /* 使用该节点的第 0 个输入 pad */
        inputs->next        = NULL;                                /* 单元素链表 */

        if ((ret = avfilter_graph_parse_ptr(graph, filtergraph, &inputs, &outputs, NULL)) < 0) /* 解析串并把剩余端点与 in/out 对接；成功后 inout 被解析器接管并置空 */
            goto fail;                                             /* 串非法或滤镜缺失等错误 */
    } else {
        if ((ret = avfilter_link(source_ctx, 0, sink_ctx, 0)) < 0) /* 无滤镜串：直接把 src 与 sink 直连，形成 passthrough 链路 */
            goto fail;                                             /* 链接失败 */
    }

    /* Reorder the filters to ensure that inputs of the custom filters are merged first */
    for (i = 0; i < graph->nb_filters - nb_filters; i++)           /* 把本次新增的滤镜个数（nb_filters - 原有数）逐个前移 */
        FFSWAP(AVFilterContext*, graph->filters[i], graph->filters[i + nb_filters]); /* 新增段与原有段交换到数组前部，保证合并顺序稳定 */

    ret = avfilter_graph_config(graph, NULL);                      /* 校验连通性并协商各 pad 的格式/尺寸/采样率 */
fail:
    avfilter_inout_free(&outputs);                                 /* 释放端点结构（若已被解析器接管则此处安全为 NULL） */
    avfilter_inout_free(&inputs);                                  /* 释放另一端点结构 */
    return ret;                                                    /* 返回配置结果 */
}

/*===========================================================================
 * configure_video_filters —— 为一路视频流装配完整的 libavfilter 滤镜图
 *
 * 参数：
 *   graph    由调用方（video_thread / stream_component_open 流程）预先 avfilter_graph_alloc
 *            出来的空滤镜图，本函数只负责往里填节点并连线；
 *   is       当前流的播放状态，提供 time_base、编码参数、帧率，以及回填 in/out 滤镜句柄；
 *   vfilters 用户 -vf / -filter:v 指定的单条滤镜链描述串，可为 NULL；
 *   frame    该流解码出的第一帧，用作确定像素格式、宽高、色彩空间/范围、alpha 模式、
 *            旋转 side data 与硬件帧上下文的依据。
 *
 * 返回值：0 表示装配成功；负值为 AVERROR 错误码，调用方据此退出播放线程。
 *
 * 滤镜图拓扑（箭头为数据流向）：
 *     [buffer(buffer)] -> (用户 -vf 链) -> (autorotate 插入的 transpose/hflip/vflip/rotate)
 *                      -> (字幕烧录 overlay、硬件 hwdownload 等由 -vf 与上游决定)
 *                      -> [buffersink]
 *   注意本函数内部用 INSERT_FILT 宏“倒序插桩”，即后插入的滤镜更靠近 buffer 源，
 *   因此自动旋转滤镜实际位于用户滤镜链之前，先完成几何纠正再交给用户滤镜。
 *
 * 与播放流程的关系：video_thread 拿到首帧后调用本函数，随后解码帧经
 * av_buffersrc_add_frame_flags(is->in_video_filter) 入图，渲染前用
 * av_buffersink_get_frame(is->out_video_filter) 取出可直接送 SDL/Vulkan 的帧。
 ==========================================================================*/
static int configure_video_filters(AVFilterGraph *graph, VideoState *is, const char *vfilters, AVFrame *frame)    /* 函数定义：装配视频滤镜图，返回 0 或负错误码 */
{
    enum AVPixelFormat pix_fmts[FF_ARRAY_ELEMS(sdl_texture_format_map)];    /* 收集“当前渲染器能直接显示的 AV 像素格式”候选表，容量按 SDL 映射表长度取上界 */
    char sws_flags_str[512] = "";    /* 存放由 -sws_dict 拼出的 libswscale 参数字符串，初值空串表示不覆盖默认缩放算法 */
    int ret;    /* 统一返回码 */
    AVFilterContext *filt_src = NULL, *filt_out = NULL, *last_filter = NULL;    /* 图入口 buffer、图出口 buffersink，以及“当前链尾”游标 last_filter */
    AVCodecParameters *codecpar = is->video_st->codecpar;    /* 视频流编码参数，用于读取 sample aspect ratio（SAR）等容器侧信息 */
    AVRational fr = av_guess_frame_rate(is->ic, is->video_st, NULL);    /* 从容器与流信息推断帧率，供 buffer 源生成正确的 pts/时长 */
    const AVDictionaryEntry *e = NULL;    /* 字典遍历游标 */
    int nb_pix_fmts = 0;    /* 已收集到的受支持像素格式个数 */
    int i, j;    /* 双层查找的循环变量 */
    AVBufferSrcParameters *par = av_buffersrc_parameters_alloc();    /* 分配 buffer 源参数结构，随后整体写入源滤镜，避免逐个设置选项 */


    /* 分配失败立即返回：此时尚未申请任何图内资源，故无需走 fail 统一清理。 */
    if (!par)    /* 参数结构分配失败 */
        return AVERROR(ENOMEM);    /* 直接返回内存不足错误码 */


    /* 把渲染后端报告的 SDL 纹理格式反查为 FFmpeg 像素格式：
     * 结果稍后作为 buffersink 的 pixel_formats 白名单，使滤镜图末端输出
     * 必然是 SDL 能够零拷贝/直接上传的格式，从而让 scale/format 自动补齐转换。 */
    for (i = 0; i < renderer_info.num_texture_formats; i++) {    /* 遍历渲染器实际支持的每一种 SDL 纹理格式 */
        for (j = 0; j < FF_ARRAY_ELEMS(sdl_texture_format_map); j++) {    /* 在静态映射表中线性查找与之对应的 FFmpeg 像素格式 */
            if (renderer_info.texture_formats[i] == sdl_texture_format_map[j].texture_fmt) {    /* 命中条件：SDL 纹理格式编号相同 */
                pix_fmts[nb_pix_fmts++] = sdl_texture_format_map[j].format;    /* 记录映射后的 AV 像素格式，同时递增计数 */
                break;    /* 一种纹理格式只取一个映射项，避免候选表出现重复值 */
            }
        }
    }


    /* 处理用户 -sws_dict（如 -sws_flags lanczos+accurate_rnd）。
     * libavfilter 内部 scale 需要的键名是 flags，而命令行习惯写 sws_flags，
     * 这里做键名改写并把多组“键=值”用冒号串成一条参数字符串。 */
    while ((e = av_dict_iterate(sws_dict, e))) {    /* 遍历用户传入的 swscale 选项字典 */
        if (!strcmp(e->key, "sws_flags")) {    /* sws_flags 这一项需要改写成 libswscale 认识的 flags 键 */
            av_strlcatf(sws_flags_str, sizeof(sws_flags_str), "%s=%s:", "flags", e->value);    /* 以 flags=值: 形式追加到缓冲区 */
        } else    /* 其余键值对保持原名直接追加 */
            av_strlcatf(sws_flags_str, sizeof(sws_flags_str), "%s=%s:", e->key, e->value);    /* 以 键=值: 形式追加到缓冲区 */
    }
    if (strlen(sws_flags_str))    /* 若拼出了任何内容 */
        sws_flags_str[strlen(sws_flags_str)-1] = '\0';    /* 去掉末尾多余的分隔冒号 */

    graph->scale_sws_opts = av_strdup(sws_flags_str);    /* 把缩放参数挂到滤镜图全局，图内所有隐式缩放共享该配置 */



    /* 创建滤镜图入口节点 buffer（现代 API 名为 buffer；实例名仍叫 ffplay_buffer）。
     * 此处只“分配”不“初始化”，因为该源的几何/色彩/帧率等参数要先填进 par 结构。 */
    filt_src = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffer"),    /* 分配名为 buffer 的源滤镜实例，固定命名 ffplay_buffer，便于 dump 滤镜图时识别 */
                                           "ffplay_buffer");
    if (!filt_src) {    /* 分配失败 */
        ret = AVERROR(ENOMEM);    /* 记为内存不足 */
        goto fail;    /* 跳转到统一出口释放 par */
    }


    /* 用首帧的实测属性 + 容器侧信息填齐 buffer 源参数。
     * 这些信息决定滤镜图对“时间戳含义、像素布局、色彩解释、是否硬件帧”的假设：
     *   - time_base 取流的时基，保证滤镜链输出的 PTS 与外部时钟一致；
     *   - sample_aspect_ratio 取自 codecpar（容器/解码器声明的 SAR），影响 sar 滤镜
     *     与显示宽高比；
     *   - hw_frames_ctx 非空表示这是硬件帧，滤镜图会在显存内完成处理。 */
    par->format              = frame->format;    /* 首帧像素格式，决定图内格式协商起点 */
    par->time_base           = is->video_st->time_base;    /* 输入时间基，沿用视频流时基 */
    par->width               = frame->width;    /* 帧宽（像素） */
    par->height              = frame->height;    /* 帧高（像素） */
    par->sample_aspect_ratio = codecpar->sample_aspect_ratio;    /* 像素宽高比 SAR，来自编码参数而非首帧 */
    par->color_space         = frame->colorspace;    /* 色彩空间（如 BT.709/BT.601） */
    par->color_range         = frame->color_range;    /* 色度范围（limited/full） */
    par->alpha_mode          = frame->alpha_mode;    /* alpha 通道直乘与否的模式 */
    par->frame_rate          = fr;    /* 帧率，供帧率相关滤镜与 buffersink 计算 */
    par->hw_frames_ctx = frame->hw_frames_ctx;    /* 硬件帧上下文；非 NULL 时滤镜链需保持硬件帧语义 */
    ret = av_buffersrc_parameters_set(filt_src, par);    /* 把填好的参数一次性应用到 buffer 源 */
    if (ret < 0)    /* 参数非法或不支持 */
        goto fail;    /* 失败统一出口 */

    ret = avfilter_init_dict(filt_src, NULL);    /* 不带附加选项地初始化 buffer 源，完成格式与时间基固化 */
    if (ret < 0)    /* 初始化失败 */
        goto fail;    /* 失败统一出口 */


    /* 创建滤镜图出口节点 buffersink：渲染线程从这里取最终帧。
     * 与源不同，它的约束以“允许的取值集合”形式给出，用于反向格式协商。 */
    filt_out = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffersink"),    /* 在图中分配名为 buffersink 的汇滤镜实例 */
                                           "ffplay_buffersink");    /* 实例固定命名 ffplay_buffersink */
    if (!filt_out) {    /* 分配失败 */
        ret = AVERROR(ENOMEM);    /* 记为内存不足 */
        goto fail;    /* 失败统一出口 */
    }


    /* 限定输出像素格式白名单为前面收集的“SDL 可显示格式”，
     * 从而促使图内自动插入必要的 format/scale 节点。 */
    if ((ret = av_opt_set_array(filt_out, "pixel_formats", AV_OPT_SEARCH_CHILDREN,    /* 以数组方式写入 pixel_formats 候选集 */
                                0, nb_pix_fmts, AV_OPT_TYPE_PIXEL_FMT, pix_fmts)) < 0)
        goto fail;    /* 白名单设置失败，跳转统一清理 */

    /* 限定色彩空间白名单。走 Vulkan 渲染器时不设置该限制：
     * VK 路径自行管理图像格式与色彩解释，交回给 SDL 的枚举反而会误判。 */
    if (!vk_renderer &&    /* 非 VK 渲染路径才限制 SDL 支持的色彩空间集合 */
        (ret = av_opt_set_array(filt_out, "colorspaces", AV_OPT_SEARCH_CHILDREN,
                                0, FF_ARRAY_ELEMS(sdl_supported_color_spaces),
                                AV_OPT_TYPE_INT, sdl_supported_color_spaces)) < 0)
        goto fail;    /* 色彩空间白名单设置失败，跳转统一清理 */


    /* 限定 alpha 模式白名单，保证带透明通道的输出能被 SDL 纹理正确解释。 */
    if ((ret = av_opt_set_array(filt_out, "alphamodes", AV_OPT_SEARCH_CHILDREN,    /* 写入 SDL 支持的 alpha 模式集合 */
                                0, FF_ARRAY_ELEMS(sdl_supported_alpha_modes),
                                AV_OPT_TYPE_INT, sdl_supported_alpha_modes)) < 0)
        goto fail;    /* alpha 模式白名单设置失败，跳转统一清理 */

    ret = avfilter_init_dict(filt_out, NULL);    /* 初始化 buffersink，使上述三项约束参与格式协商 */
    if (ret < 0)    /* 初始化失败 */
        goto fail;    /* 失败统一出口 */

    last_filter = filt_out;    /* 链尾游标指向出口，后续 INSERT_FILT 会依次插在出口之前 */


/*===========================================================================
 * INSERT_FILT —— 内部辅助宏：在“当前链尾”之前插入一个滤镜并重新连线
 *
 * 展开语义（do{...}while(0) 包裹，保证在 if/else 中作为单条语句安全使用）：
 *   1) 声明局部指针 filt_ctx（块作用域，避免与外层同名变量冲突）；
 *   2) avfilter_graph_create_filter 按滤镜名创建实例并自动初始化，实例名
 *      由字面量 "ffplay_" 与传入的 name 拼接而成（因此 name 必须是字符串字面量）；
 *      arg 为该滤镜的选项串（形如 "key=value:key2=value2"），可为 NULL；
 *   3) 失败时给外层函数已声明的 ret 赋值并 goto fail —— 宏依赖外层作用域
 *      存在名为 ret 的 int 与名为 fail 的标签，属于隐式契约；
 *   4) avfilter_link 把新滤镜的输出 pad0 接到原来的链尾 last_filter 的输入 pad0；
 *   5) 链尾游标更新为新滤镜。
 *
 * 参数：name 滤镜名字符串字面量；arg 该滤镜的选项串（字符串字面量、char 数组
 *       或 NULL）。
 *
 * 关键副作用：连线方向是 新滤镜 -> 旧链尾，所以“越晚调用 INSERT_FILT，滤镜越靠近
 * buffer 源”，最终执行顺序与调用顺序相反（下方原注释亦强调此点）。
 *
 * 注意：本宏每一行都以反斜杠续行，任何行尾追加注释都会破坏续行、导致编译错误。
 ==========================================================================*/
/* Note: this macro adds a filter before the lastly added filter, so the
 * processing order of the filters is in reverse */
#define INSERT_FILT(name, arg) do {                                          \
    AVFilterContext *filt_ctx;                                               \
                                                                             \
    ret = avfilter_graph_create_filter(&filt_ctx,                            \
                                       avfilter_get_by_name(name),           \
                                       "ffplay_" name, arg, NULL, graph);    \
    if (ret < 0)                                                             \
        goto fail;                                                           \
                                                                             \
    ret = avfilter_link(filt_ctx, 0, last_filter, 0);                        \
    if (ret < 0)                                                             \
        goto fail;                                                           \
                                                                             \
    last_filter = filt_ctx;                                                  \
} while (0)


    /* ---- 自动旋转 ----
     * 手机等设备拍摄的竖屏视频常把真实方向记在“显示矩阵”里而非真正旋转像素。
     * autorotate（默认 1，可用 -autorotate 0 关闭）打开时，把矩阵翻译成
     * 等效的 transpose / hflip / vflip / rotate 滤镜插进链里，
     * 使后续滤镜与渲染看到的都是已摆正的画面。 */
    if (autorotate) {    /* 仅在允许自动旋转时执行 */
        double theta = 0.0;    /* 从矩阵解出的旋转角度（度，逆时针为正） */
        int32_t *displaymatrix = NULL;    /* 3x3 仿射显示矩阵，行主序共 9 个 32 位定点值 */
        AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);    /* 优先在解码帧的 side data 中查找显示矩阵 */
        if (sd)    /* 帧级存在该 side data */
            displaymatrix = (int32_t *)sd->data;    /* 取帧级矩阵数据指针 */
        if (!displaymatrix) {    /* 帧级没有时，回退到流级（码流层）的 side data */

            /* 有些容器（如 MP4 的 tkhd）只把旋转写在流/包层，
             * 这里从 codecpar 的 coded_side_data 列表中取同一类型的数据。 */
            const AVPacketSideData *psd = av_packet_side_data_get(is->video_st->codecpar->coded_side_data,    /* 在流级 side data 中查显示矩阵 */
                                                                  is->video_st->codecpar->nb_coded_side_data,
                                                                  AV_PKT_DATA_DISPLAYMATRIX);
            if (psd)    /* 流级存在该数据 */
                displaymatrix = (int32_t *)psd->data;    /* 采用流级矩阵 */
        }
        theta = get_rotation(displaymatrix);    /* 由矩阵反解旋转角；矩阵为空时返回 0，等价于不旋转 */


        /* 下面按角度分支选择代价最小的几何滤镜：
         * 90/270 度用 transpose（一次转置即可，必要时带翻转），
         * 180 度用两次翻转，其他角度才用通用 rotate 滤镜。
         * displaymatrix[3]（m01）与 [0]（m00）、[4]（m10）的符号指示镜像方向。 */
        if (fabs(theta - 90) < 1.0) {    /* 顺时针约 90 度 */
            INSERT_FILT("transpose", displaymatrix[3] > 0 ? "cclock_flip" : "clock");    /* 90 度转置；m01 为正表示还需翻转，故用 cclock_flip，否则 clock */
        } else if (fabs(theta - 180) < 1.0) {    /* 约 180 度 */
            if (displaymatrix[0] < 0)    /* m00 为负说明水平方向镜像 */
                INSERT_FILT("hflip", NULL);    /* 插入水平翻转滤镜 */
            if (displaymatrix[4] < 0)    /* m10 为负说明垂直方向镜像 */
                INSERT_FILT("vflip", NULL);    /* 插入垂直翻转滤镜 */
        } else if (fabs(theta - 270) < 1.0) {    /* 顺时针约 270 度（即逆时针 90 度） */
            INSERT_FILT("transpose", displaymatrix[3] < 0 ? "clock_flip" : "cclock");    /* 270 度转置；m01 为负时用 clock_flip，否则 cclock */
        } else if (fabs(theta) > 1.0) {    /* 非 90 度倍数的任意角度 */
            char rotate_buf[64];    /* rotate 滤镜选项缓冲区 */
            snprintf(rotate_buf, sizeof(rotate_buf), "%f*PI/180", theta);    /* 把角度换算成“度数*PI/180”表达式，由滤镜内部求值为弧度 */
            INSERT_FILT("rotate", rotate_buf);    /* 插入通用 rotate 滤镜完成任意角度旋转 */
        } else {    /* 角度近似 0，即无需旋转 */
            if (displaymatrix && displaymatrix[4] < 0)    /* 矩阵仍存在且 m10 为负：只是画面上下颠倒 */
                INSERT_FILT("vflip", NULL);    /* 只补一次垂直翻转即可 */
        }
    }


    /* 把用户滤镜链（-vf / -filter:v，含 -vf 里用 sub2video 方式烧录字幕、
     * 以及 hwdownload/hwmap 等硬件帧落地滤镜）接到 buffer 源与当前链尾之间，
     * 并完成整图 avfilter_graph_config 的连通性与格式协商。
     * 参数顺序为 (图, 用户链描述, 源, 汇)，用户链为空时仅完成源到汇的直连与校验。 */
    if ((ret = configure_filtergraph(graph, vfilters, filt_src, last_filter)) < 0)    /* 解析用户滤镜串并整图配置，失败则退出 */
        goto fail;    /* 配置失败，统一清理 */


    /* 回填播放线程所需的两个句柄：
     * in_video_filter  —— 解码帧通过 av_buffersrc_add_frame_flags 注入点；
     * out_video_filter —— 渲染前通过 av_buffersink_get_frame 取帧点。
     * 二者缺一，video_thread 就无法把解码、滤镜、渲染串成流水线。 */
    is->in_video_filter  = filt_src;    /* 记录滤镜图入口节点 */
    is->out_video_filter = filt_out;    /* 记录滤镜图出口节点 */


    /* 统一错误出口：无论哪一步失败，都只释放本函数拥有的 par；
     * 滤镜图本身由调用方持有并负责 avfilter_graph_free。 */
fail:    /* 统一失败标签 */
    av_freep(&par);    /* 释放 buffer 源参数结构并把指针置空 */
    return ret;    /* 返回成功或错误码 */
}


/*===========================================================================
 * configure_audio_filters —— 构建/重建一路音频的滤镜图
 *
 * 参数：
 *   is                 音频流的播放状态；本函数自行销毁并重建 is->agraph，
 *                      并回填 in_audio_filter / out_audio_filter；
 *   afilters           用户 -af / -filter:a 指定的滤镜链描述串，可为 NULL；
 *   force_output_format 非 0 时，把输出声道布局与采样率强制钉死为 audio_tgt
 *                      （即音频设备实际要求的格式）；为 0 时只固定采样格式为 s16，
 *                      其余交由格式协商决定，留给 audio_open 再做重采样适配。
 *
 * 返回值：0 成功；负值为 AVERROR 错误码。
 *
 * 滤镜图拓扑：
 *   [abuffer(ffplay_abuffer)] -> (用户 -af 链，如 volume/atempo/aresample)
 *                             -> [abuffersink(ffplay_abuffersink)]
 *   源端参数（采样率、采样格式、声道布局、time_base=1/采样率）取自
 *   is->audio_filter_src —— 即解码器实际输出的格式；
 *   汇端约束固定采样格式为 s16，因为 SDL 回调路径按 16 位整数消费音频数据。
 *
 * 与播放流程的关系：stream_component_open 以 force_output_format=0 预建一次，
 * audio_thread 在 audio_open 拿到设备实际参数后以 1 重建一次；
 * 之后 audio_convert_frame 流程把解码帧送 in_audio_filter、从 out_audio_filter 取帧。
 ==========================================================================*/
static int configure_audio_filters(VideoState *is, const char *afilters, int force_output_format)    /* 函数定义：装配音频滤镜图，返回 0 或负错误码 */
{
    AVFilterContext *filt_asrc = NULL, *filt_asink = NULL;    /* 音频源 abuffer 与汇 abuffersink 节点指针 */
    char aresample_swr_opts[512] = "";    /* 由 -swr_opts 拼出的重采样参数字符串 */
    const AVDictionaryEntry *e = NULL;    /* 字典遍历游标 */
    AVBPrint bp;    /* 动态缓冲区，用于打印声道布局字符串 */
    char asrc_args[256];    /* abuffer 源的选项串缓冲区 */
    int ret;    /* 统一返回码 */


    /* 每次调用都从零重建：切流、seek 后解码格式可能变化，
     * 复用旧图会导致源端参数与实际帧不匹配而报错。 */
    avfilter_graph_free(&is->agraph);    /* 销毁上一幅音频滤镜图并置空指针 */
    if (!(is->agraph = avfilter_graph_alloc()))    /* 申请新的滤镜图，失败直接返回 */
        return AVERROR(ENOMEM);    /* 内存不足，此时尚无已分配资源需要回收 */
    is->agraph->nb_threads = filter_nbthreads;    /* 应用 -filter_threads 指定的滤镜图线程数（0 表示默认） */

    av_bprint_init(&bp, 0, AV_BPRINT_SIZE_AUTOMATIC);    /* 初始化自动扩容的动态缓冲区 */


    /* 把用户 -swr_opts（如 -swr_opts cutoff=0.95:dbl_in_range=1）串成
     * “键=值:键=值”形式，再作为图级 aresample_swr_opts 选项透传给图内
     * 所有被自动插入的 aresample 滤镜。 */
    while ((e = av_dict_iterate(swr_opts, e)))    /* 遍历 swr 选项字典 */
        av_strlcatf(aresample_swr_opts, sizeof(aresample_swr_opts), "%s=%s:", e->key, e->value);    /* 逐项以 键=值: 追加 */
    if (strlen(aresample_swr_opts))    /* 若有内容 */
        aresample_swr_opts[strlen(aresample_swr_opts)-1] = '\0';    /* 去掉结尾多余的分隔冒号 */
    av_opt_set(is->agraph, "aresample_swr_opts", aresample_swr_opts, 0);    /* 写入图级选项，供图内 aresample 使用 */

    av_channel_layout_describe_bprint(&is->audio_filter_src.ch_layout, &bp);    /* 把解码输出的声道布局写成文本（如 stereo、5.1），供 abuffer 参数使用 */


    /* 拼装 abuffer 源的选项串。time_base 取 1/采样率，
     * 这是音频滤镜链的标准约定，意味着 pts 单位是“一个采样点”。 */
    ret = snprintf(asrc_args, sizeof(asrc_args),    /* 填入采样率、采样格式名、时基与声道布局 */
                   "sample_rate=%d:sample_fmt=%s:time_base=%d/%d:channel_layout=%s",
                   is->audio_filter_src.freq, av_get_sample_fmt_name(is->audio_filter_src.fmt),
                   1, is->audio_filter_src.freq, bp.str);


    /* 创建并直接初始化音频源节点 abuffer（create_filter 一步完成创建+初始化）。 */
    ret = avfilter_graph_create_filter(&filt_asrc,    /* 用刚拼好的参数创建 ffplay_abuffer 源节点 */
                                       avfilter_get_by_name("abuffer"), "ffplay_abuffer",
                                       asrc_args, NULL, is->agraph);
    if (ret < 0)    /* 创建失败 */
        goto end;    /* 跳转到 end 收尾 */


    /* 同样先分配、再按选项写入，最后 init，以便分步设置多个数组型选项。 */
    filt_asink = avfilter_graph_alloc_filter(is->agraph, avfilter_get_by_name("abuffersink"),    /* 分配 ffplay_abuffersink 汇节点 */
                                             "ffplay_abuffersink");
    if (!filt_asink) {    /* 分配失败 */
        ret = AVERROR(ENOMEM);    /* 记为内存不足 */
        goto end;    /* 跳转到 end 收尾 */
    }


    /* 输出采样格式恒定为 s16：SDL 音频回调按 16 位小端整数读取缓冲区，
     * 因此把格式转换压力放到滤镜图内部完成。 */
    if ((ret = av_opt_set(filt_asink, "sample_formats", "s16", AV_OPT_SEARCH_CHILDREN)) < 0)    /* 限定汇节点只接受 s16 采样格式 */
        goto end;    /* 设置失败则收尾 */

    if (force_output_format) {    /* 需要严格匹配音频设备目标格式时 */

        /* 把声道布局与采样率也钉死为 audio_tgt，使滤镜图直接产出设备可播放的数据，
         * 省去 audio_open 之后的二次重采样（audio_convert_frame 路径）。 */
        if ((ret = av_opt_set_array(filt_asink, "channel_layouts", AV_OPT_SEARCH_CHILDREN,    /* 以数组形式写入唯一允许的声道布局 */
                                    0, 1, AV_OPT_TYPE_CHLAYOUT, &is->audio_tgt.ch_layout)) < 0)
            goto end;    /* 设置失败则收尾 */
        if ((ret = av_opt_set_array(filt_asink, "samplerates", AV_OPT_SEARCH_CHILDREN,    /* 以数组形式写入唯一允许的采样率 */
                                    0, 1, AV_OPT_TYPE_INT, &is->audio_tgt.freq)) < 0)
            goto end;    /* 设置失败则收尾 */
    }

    ret = avfilter_init_dict(filt_asink, NULL);    /* 初始化汇节点，使上述约束参与格式协商 */
    if (ret < 0)    /* 初始化失败 */
        goto end;    /* 收尾 */


    /* 接入用户 -af 链并完成整图配置（连通性检查 + 各 pad 格式协商）。 */
    if ((ret = configure_filtergraph(is->agraph, afilters, filt_asrc, filt_asink)) < 0)    /* 解析用户音频滤镜串并配置全图 */
        goto end;    /* 配置失败则收尾 */


    /* 回填句柄：audio_thread 用 in_audio_filter 注帧、out_audio_filter 取帧，
     * audio_convert_frame 亦依赖这两个节点完成重采样链路。 */
    is->in_audio_filter  = filt_asrc;    /* 记录音频滤镜图入口 */
    is->out_audio_filter = filt_asink;    /* 记录音频滤镜图出口 */


    /* 统一收尾出口：失败时把整幅图释放掉，避免留下半初始化的图被后续误用；
     * 成功时保留 is->agraph 供音频线程使用。最后归还动态缓冲区。 */
end:    /* 统一收尾标签 */
    if (ret < 0)    /* 前面任一步骤返回了负值 */
        avfilter_graph_free(&is->agraph);    /* 失败则销毁刚建好的滤镜图 */
    av_bprint_finalize(&bp, NULL);    /* 释放声道布局字符串缓冲区 */

    return ret;    /* 返回装配结果 */
}
/*
 * 分段文件 part_09：逐字对应 fftools/ffplay.c 原文件第 2125~2351 行。
 * 本段包含四条播放线程中的三条（audio_thread、video_thread、subtitle_thread）
 * 以及统一的线程启动辅助函数 decoder_start。只做注释，未改动任何代码。
 *
 * 【四条线程与队列的生产消费关系】
 *   read_thread（读线程，不在本段）
 *       解复用器 av_read_frame 取出 AVPacket，按流类型投递到三个 PacketQueue：
 *       is->videoq、is->audioq、is->subtitleq；遇到 seek 时调用
 *       packet_queue_flush 把队列清空并让 PacketQueue.serial 自增。
 *   video_thread（本段）
 *       消费 is->videoq -> 解码 -> 视频滤镜图（buffer..buffersink）
 *       -> queue_picture 生产到 is->pictq（FrameQueue），供显示刷新消费。
 *   audio_thread（本段）
 *       消费 is->audioq -> 解码 -> 音频滤镜图（abuffer..abuffersink）
 *       -> 生产到 is->sampq；真正的重采样到声卡格式、以及 audio_diff/avdiff
 *       与 is->audclk 主时钟的推进发生在 audio_callback/synchronise_audio
 *       （原文件 2380 行以后，不在本段），本线程只负责把滤镜输出帧入队。
 *   subtitle_thread（本段）
 *       消费 is->subtitleq -> avcodec_decode_subtitle2 解码 AVSubtitle
 *       -> 生产到 is->subpq，显示时再与 is->vidclk 比较决定是否还在显示期。
 *
 * 【serial（流水号）语义】
 *   每个 PacketQueue 有 serial，每个 Decoder 有 pkt_serial，每个 Clock 有
 *   serial，每个 Frame 入队时记录自己属于哪一代。seek/换流后队列 serial 递增，
 *   decoder_decode_frame 会自动 avcodec_flush_buffers 并丢弃旧包；本段各线程
 *   在把帧入队时写入当前 pkt_serial，消费端（video_refresh / audio_callback）
 *   发现 serial 与当前时钟 serial 不一致就丢弃该帧，从而避免旧数据串进新位置。
 *
 * 【退出路径】
 *   两条解码线程都通过“队列被 abort”退出：stream_close/quit 时
 *   packet_queue_abort 把 PacketQueue.abort_request 置 1 并广播条件变量，
 *   packet_queue_get 返回 -1，decoder_decode_frame 返回 -1，线程 goto the_end
 *   或 return；video_thread 还会在滤镜构建失败时主动 SDL_PushEvent(FF_QUIT_EVENT)
 *   触发主循环退出。EOF 路径则通过 decoder.finished 标记，使同一 serial 内
 *   不重复向解码器送 NULL 包。
 */

/*
 * audio_thread —— 音频解码线程
 *
 * 作用：作为 is->sampq（FrameQueue，容量 SAMPLE_QUEUE_SIZE）的唯一生产者，
 *       循环从 is->audioq（PacketQueue）取包、解码为 AVFrame、按需重建音频
 *       滤镜图（is->agraph，入口 is->in_audio_filter / 出口 is->out_audio_filter），
 *       把滤镜输出帧连同 pts/duration/serial 一起写入 sampq 槽位。
 *
 * 参数：arg 实际类型为 VideoState*，即整个播放器的共享状态对象。
 * 返回：0 表示正常结束（EOF 或被 abort 后循环自然退出），负值为出错码。
 *
 * 线程语义：
 *   - is->agraph 由本线程独占创建与销毁（configure_audio_filters 在本线程内调用），
 *     因此退出时在 the_end 处 avfilter_graph_free(&is->agraph)。
 *   - frame 复用同一块 AVFrame：一次装解码器输出，随后被 av_buffersrc_add_frame
 *     与 av_buffersink_get_frame_flags 反复填充；入队时 av_frame_move_ref 零拷贝转移。
 *   - 与 clock 的关系：本线程不直接写 is->audclk；它生产的 sampq 由
 *     audio_callback 取走播放，audio_callback 再更新 is->audio_clock 并
 *     set_clock_at(&is->audclk, ...)，同时用 audio_diff/avdiff 做音视频同步。
 *   - is->audio_filter_src 记录“当前滤镜图是按什么源参数配置的”，与帧参数比较
 *     得出 reconfigure；last_serial 保证 seek（pkt_serial 变化）后必定重建。
 */
static int audio_thread(void *arg)                                  /* 线程入口：签名符合 SDL_CreateThread 的回调要求，返回线程退出码 */
{
    VideoState *is = arg;                                           /* 还原播放器全局状态（解码器、队列、时钟、滤镜都挂在上面） */
    AVFrame *frame = av_frame_alloc();                              /* 分配整个线程复用的解码/滤镜输出帧容器 */
    Frame *af;                                                      /* 指向 sampq 中“可写槽位”的指针，避免帧结构整体拷贝 */
    int last_serial = -1;                                           /* 上一次配置音频滤镜图时的解码流水号，-1 表示尚未配置过 */
    int reconfigure;                                                /* 本次是否需要重建音频滤镜图的判定结果 */
    int got_frame = 0;                                              /* 1 表示 decoder_decode_frame 取到了一帧解码数据 */
    AVRational tb;                                                  /* pts 换算成秒所使用的时基，先取解码帧时基后取 buffersink 时基 */
    int ret = 0;                                                    /* 复用变量：既是循环条件，也是最终线程返回值 */

    if (!frame)                                                     /* 帧容器分配失败则线程无从工作 */
        return AVERROR(ENOMEM);                                     /* 直接返回内存不足，调用方通过 SDL 线程返回值观察到失败 */

    do {                                                            /* 循环直到出现“硬错误”；EAGAIN 与 EOF 时 decoder_decode_frame 返回 0，循环继续 */
        /*
         * 取一帧解码结果：decoder_decode_frame 内部完成
         *   packet_queue_get(&is->audioq) -> avcodec_send_packet ->
         *   avcodec_receive_frame，并在 pkt_serial 变化时 avcodec_flush_buffers、
         *   在收到 NULL 包（EOF）后返回 0 并把 d->finished 置为当前 serial。
         * 第二个参数传 frame（要音频帧），第三个参数传 NULL（不需要字幕）。
         */
        if ((got_frame = decoder_decode_frame(&is->auddec, frame, NULL)) < 0)
            goto the_end;                                           /* 负值表示队列被 abort 或解码致命错误，走统一清理退出 */

        if (got_frame) {                                            /* 仅当确实拿到解码帧才做格式检查、滤镜与入队 */
                tb = (AVRational){1, frame->sample_rate};           /* 解码帧时基：以采样点为单位，1 个采样点 = 1/采样率 秒 */

                /*
                 * 是否需要重建音频滤镜图：四个“或”条件任一成立即重建。
                 * 前三条比较源格式（采样格式+声道数、声道布局、采样率），
                 * 第四条比较流水号：seek 之后必须按新流参数重新配置 abuffer。
                 */
                reconfigure =
                    cmp_audio_fmts(is->audio_filter_src.fmt, is->audio_filter_src.ch_layout.nb_channels,   /* 采样格式或声道个数与上次配置不同 */
                                   frame->format, frame->ch_layout.nb_channels)    ||   /* 与当前解码帧的真实格式做对比 */
                    av_channel_layout_compare(&is->audio_filter_src.ch_layout, &frame->ch_layout) ||   /* 声道布局不同（如 stereo 变 5.1），非 0 即不同 */
                    is->audio_filter_src.freq           != frame->sample_rate ||   /* 采样率变化（如 44100 变 48000） */
                    is->auddec.pkt_serial               != last_serial;            /* 发生了 seek/换流，滤镜图必须重建 */

                if (reconfigure) {                                  /* 进入重建分支：先更新记录的源参数，再重建滤镜图 */
                    char buf1[1024], buf2[1024];                    /* 两个声道布局的可读描述串缓冲，仅供调试日志使用 */
                    av_channel_layout_describe(&is->audio_filter_src.ch_layout, buf1, sizeof(buf1));   /* 描述“旧”声道布局 */
                    av_channel_layout_describe(&frame->ch_layout, buf2, sizeof(buf2));                 /* 描述“新”声道布局 */
                    av_log(NULL, AV_LOG_DEBUG,                      /* 打印格式变化详情，便于排查爆音/变速等问题 */
                           "Audio frame changed from rate:%d ch:%d fmt:%s layout:%s serial:%d to rate:%d ch:%d fmt:%s layout:%s serial:%d\n",   /* 旧->新的采样率/声道/格式/布局/serial */
                           is->audio_filter_src.freq, is->audio_filter_src.ch_layout.nb_channels, av_get_sample_fmt_name(is->audio_filter_src.fmt), buf1, last_serial,   /* 旧参数：采样率、声道数、采样格式名、旧布局、旧 serial */
                           frame->sample_rate, frame->ch_layout.nb_channels, av_get_sample_fmt_name(frame->format), buf2, is->auddec.pkt_serial);   /* 新参数：来自当前解码帧与新 serial */

                    is->audio_filter_src.fmt            = frame->format;   /* 记录新采样格式，作为下次比较的基准 */
                    ret = av_channel_layout_copy(&is->audio_filter_src.ch_layout, &frame->ch_layout);   /* 深拷贝新声道布局（内部会分配字符串） */
                    if (ret < 0)                                    /* 布局拷贝失败（通常是内存不足） */
                        goto the_end;                               /* 无法继续，直接退出线程 */
                    is->audio_filter_src.freq           = frame->sample_rate;   /* 记录新采样率 */
                    last_serial                         = is->auddec.pkt_serial; /* 记录本次滤镜图归属的流水号 */

                    if ((ret = configure_audio_filters(is, afilters, 1)) < 0)   /* 重建 is->agraph：force_output_format=1 表示按音频输出目标 audio_tgt 强制重采样 */
                        goto the_end;                               /* 滤镜图配置失败（如 afilters 表达式非法）则退出 */
                }

            /* 把解码帧推入音频滤镜图入口 abuffer（is->in_audio_filter），触发图内滤镜链计算 */
            if ((ret = av_buffersrc_add_frame(is->in_audio_filter, frame)) < 0)
                goto the_end;                                       /* 入口拒绝该帧（格式不匹配/内存不足）则退出 */

            /* 循环从滤镜图出口 abuffersink 取帧：一次输入可能产生 0..N 帧输出（aresample/atempo 会改变帧长） */
            while ((ret = av_buffersink_get_frame_flags(is->out_audio_filter, frame, 0)) >= 0) {
                FrameData *fd = frame->opaque_ref ? (FrameData*)frame->opaque_ref->data : NULL;    /* 取滤镜透传的包元数据（pkt_pos 等），无则 NULL */
                tb = av_buffersink_get_time_base(is->out_audio_filter);                             /* 滤镜可能改变时基，用 sink 的 time_base 换算秒 */
                if (!(af = frame_queue_peek_writable(&is->sampq)))                                 /* 申请 sampq 可写槽：队列满时在此阻塞等待消费者腾出空间 */
                    goto the_end;                             /* 返回 NULL 意味着关联的 PacketQueue 已 abort，线程必须结束 */

                af->pts = (frame->pts == AV_NOPTS_VALUE) ? NAN : frame->pts * av_q2d(tb);         /* 存为“秒”：无 pts 时写 NAN 表示未知时间 */
                af->pos = fd ? fd->pkt_pos : -1;            /* 记录对应数据包在输入文件中的字节偏移，供状态显示与 seek 参考 */
                af->serial = is->auddec.pkt_serial;         /* 打上当前的解码流水号，消费端据此丢弃过期代际的帧 */
                af->duration = av_q2d((AVRational){frame->nb_samples, frame->sample_rate});   /* 本帧时长（秒）= 采样点数 / 采样率 */

                av_frame_move_ref(af->frame, frame);        /* 零拷贝：帧的数据缓冲转移到队列槽位，frame 随之清空以便复用 */
                frame_queue_push(&is->sampq);               /* 提交槽位（可用帧数 +1）并唤醒等待中的 audio_callback */

                if (is->audioq.serial != is->auddec.pkt_serial)   /* 处理过程中发生了 seek：包队列已进入新代际 */
                    break;                                  /* 停止继续吐帧，回到外层循环 flush 解码器并丢弃旧包 */
            }
            if (ret == AVERROR_EOF)                         /* 滤镜图出口报 EOF：解码器已送过 NULL 包且滤镜链已冲刷干净 */
                is->auddec.finished = is->auddec.pkt_serial;/* 标记“本 serial 已解完”，避免 decoder_decode_frame 重复送 NULL 包 */
        }
    } while (ret >= 0 || ret == AVERROR(EAGAIN) || ret == AVERROR_EOF);   /* 只要不是致命错误就继续：EAGAIN 表示暂无数据，EOF 表示已冲刷 */
 the_end:                                                   /* 统一退出标签（原文此处带一个前导空格，保持逐字一致） */
    avfilter_graph_free(&is->agraph);                       /* 释放本线程独占的音频滤镜图，其入口/出口句柄随之失效 */
    av_frame_free(&frame);                                  /* 释放复用的 AVFrame（若已被 move_ref 清空则只释放外壳） */
    return ret;                                             /* 返回最后一次 ret：0 表示正常结束，负值表示错误码 */
}

/*
 * decoder_start —— 统一启动一条解码线程
 *
 * 作用：先把目标 PacketQueue 标记为“运行中”（packet_queue_start 会清掉
 *       abort_request、把 serial 自增并把空队列条件变量恢复为可等待状态），
 *       再用 SDL_CreateThread 创建真正的 worker 线程执行 fn(arg)。
 *
 * 参数：
 *   d          : 指向 video/aud/sub 三个 Decoder 之一（其 queue 字段指明消费哪个包队列）。
 *   fn         : 线程主体，如 video_thread / audio_thread / subtitle_thread。
 *   thread_name: SDL 线程名，出现在调试器与线程调试信息中。
 *   arg        : 透传给 fn 的参数，实际都是 VideoState*。
 * 返回：0 成功；AVERROR(ENOMEM) 表示线程创建失败。
 *
 * 线程语义：serial 自增发生在这里，意味着“新线程从一开始就属于新的一代”，
 *           旧线程遗留的在途帧因 serial 不符会被消费端丢弃。
 *           d->decoder_tid 保存句柄，stream_close/stream_component_flush
 *           用 SDL_WaitThread 回收，避免线程泄漏。
 */
static int decoder_start(Decoder *d, int (*fn)(void *), const char *thread_name, void* arg)   /* 参数含义见上方块注释；fn 为线程入口函数指针 */
{
    packet_queue_start(d->queue);                           /* 队列复位：清 abort_request、serial++、初始化锁与条件变量，准备接收/等待数据 */
    d->decoder_tid = SDL_CreateThread(fn, thread_name, arg);   /* 创建解码 worker，句柄存入 Decoder，便于后续 SDL_WaitThread 回收 */
    if (!d->decoder_tid) {                                  /* 创建线程失败（系统资源不足等） */
        av_log(NULL, AV_LOG_ERROR, "SDL_CreateThread(): %s\n", SDL_GetError());   /* 打印 SDL 最后错误串，便于定位失败原因 */
        return AVERROR(ENOMEM);                             /* 向上返回失败，调用方（stream_open）据此回滚 */
    }
    return 0;                                               /* 线程启动成功 */
}

/*
 * video_thread —— 视频解码线程（is->pictq 的唯一生产者）
 *
 * 作用：循环 get_video_frame（解码 + 提前丢帧）取帧 -> 按需重建视频滤镜图
 *       （buffer 源 .. buffersink 汇，构建逻辑在 configure_video_filters）
 *       -> av_buffersrc_add_frame 推入 -> av_buffersink_get_frame_flags 取出
 *       -> queue_picture 写入 is->pictq（FrameQueue），最终由 video_refresh
 *       按主时钟调度上屏并更新 is->vidclk。
 *
 * 参数：arg 为 VideoState*。
 * 返回：始终返回 0（退出码不区分错误，错误只导致线程结束；真正的致命错误由
 *       the_end 之前的 SDL_PushEvent(FF_QUIT_EVENT) 通知主循环整体退出）。
 *
 * 滤镜交互（本线程的局部 graph 与音频线程的 is->agraph 相互独立）：
 *   - configure_video_filters 会把创建出来的源/汇句柄回填到
 *     is->in_video_filter / is->out_video_filter，本线程随后把它们缓存进局部
 *     filt_in / filt_out，以免每帧重复读取全局字段。
 *   - filt_in 是 buffer 源：推帧入口；filt_out 是 buffersink 汇：取帧出口。
 *     推入的帧携带 hw_frames_ctx（硬解帧），configure_video_filters 只允许
 *     SDL 支持的纹理格式作为 sink 输出，格式协商与硬帧下载由滤镜图内部完成，
 *     因此这里没有额外的 av_hwframe_transfer_data 调用。
 *   - 局部 last_w/last_h/last_format/last_serial/last_vfilter_idx 是“图参数指纹”，
 *     任一变化（分辨率变化、像素格式变化、seek、-vf 列表切换）都会销毁旧图重建。
 *
 * serial 同步（与音频通路完全镜像）：
 *   - 入队用 is->viddec.pkt_serial，pictq 槽位记录的 serial 由 video_refresh
 *     与 is->vidclk.serial 比较，旧代际帧被丢弃；
 *   - 取帧循环内检测 is->videoq.serial != is->viddec.pkt_serial，一旦 seek 立即
 *     break 回到外层，对应 audio_thread 中检测 is->audioq.serial 的那一行。
 *
 * EOF 与 abort 退出路径：
 *   - get_video_frame 返回 <0（队列 abort_request 或解码致命错误）-> goto the_end；
 *   - 滤镜出口返回 AVERROR_EOF（EOF 冲刷，即解码器送 NULL 包后滤镜排空）-> 记录
 *     viddec.finished 并把 ret 归 0 继续；
 *   - 主循环是 for(;;)，正常情况下永不主动跳出，只能靠 abort_request 让
 *     decoder_decode_frame 返回 -1 结束线程；the_end 统一释放 graph 与 frame。
 */
static int video_thread(void *arg)                          /* 线程入口：与 audio_thread 同构，负责视频通路 */
{
    VideoState *is = arg;                                   /* 还原播放器全局状态 */
    AVFrame *frame = av_frame_alloc();                      /* 复用的帧容器：先装解码输出，再装滤镜输出 */
    double pts;                                             /* 滤镜输出帧的显示时间戳（单位：秒） */
    double duration;                                        /* 该帧的显示持续时间（秒），由输出帧率推算 */
    int ret;                                                /* 各步骤返回码 */
    AVRational tb = is->video_st->time_base;                /* 初始时基取自视频流，之后会被 buffersink 的输出时基覆盖 */
    AVRational frame_rate = av_guess_frame_rate(is->ic, is->video_st, NULL);   /* 探测平均帧率，用于计算每帧 duration；可能不可用 */

    AVFilterGraph *graph = NULL;                            /* 本线程私有的视频滤镜图（与音频线程的 is->agraph 相互独立） */
    AVFilterContext *filt_out = NULL, *filt_in = NULL;      /* 缓存滤镜图的汇(buffersink)与源(buffer)，避免每帧回读全局字段 */
    int last_w = 0;                                         /* 上次建图时的宽度 */
    int last_h = 0;                                         /* 上次建图时的高度 */
    enum AVPixelFormat last_format = -2;                    /* 上次建图时的像素格式，-2 表示“从未建图” */
    int last_serial = -1;                                   /* 上次建图时的解码流水号 */
    int last_vfilter_idx = 0;                               /* 上次建图时使用的 -vf 滤镜列表下标，运行时切换 -vf 会变化 */

    if (!frame)                                             /* 帧容器分配失败 */
        return AVERROR(ENOMEM);                             /* 线程直接失败返回 */

    for (;;) {                                              /* 无限循环：仅靠错误/abort 跳出，无数据时由包队列阻塞等待 */
        /*
         * 取一帧：内部先 decoder_decode_frame 解码，再根据 framedrop 选项
         * 与主时钟差值做“提前丢帧”（early drop），被丢的帧直接 unref 并返回 0。
         */
        ret = get_video_frame(is, frame);                   /* 返回值 <0 出错、0 无可用帧（含被丢弃）、1 取到帧 */
        if (ret < 0)                                        /* 队列被 abort 或解码致命错误 */
            goto the_end;                                   /* 走清理退出，释放滤镜图与帧 */
        if (!ret)                                           /* 无帧或该帧已被丢弃 */
            continue;                                       /* 回到循环顶部重新等待/解码下一帧 */

        /*
         * 判断是否需要重建滤镜图：分辨率、像素格式、流水号、-vf 下标
         * 任一变化都必须重建，因为 buffer 源参数与硬件帧上下文初始化后不可变。
         */
        if (   last_w != frame->width                       /* 宽度变化（如流内分辨率切换） */
            || last_h != frame->height                      /* 高度变化 */
            || last_format != frame->format                 /* 像素格式变化（含硬解格式与 CPU 格式之间的切换） */
            || last_serial != is->viddec.pkt_serial         /* seek 或换流导致流水号变化 */
            || last_vfilter_idx != is->vfilter_idx) {       /* 用户按 v 键切换了 -vf 滤镜预设 */
            av_log(NULL, AV_LOG_DEBUG,                      /* 打印滤镜图重建原因（旧参数 -> 新参数） */
                   "Video frame changed from size:%dx%d format:%s serial:%d to size:%dx%d format:%s serial:%d\n",   /* 日志格式串 */
                   last_w, last_h,                          /* 旧尺寸 */
                   (const char *)av_x_if_null(av_get_pix_fmt_name(last_format), "none"), last_serial,   /* 旧像素格式名（未知时为 none）与旧流水号 */
                   frame->width, frame->height,             /* 新尺寸 */
                   (const char *)av_x_if_null(av_get_pix_fmt_name(frame->format), "none"), is->viddec.pkt_serial);   /* 新像素格式名与新流水号 */
            avfilter_graph_free(&graph);                    /* 销毁旧滤镜图（graph 指针会被置 NULL） */
            graph = avfilter_graph_alloc();                 /* 分配新的空滤镜图 */
            if (!graph) {                                   /* 分配失败 */
                ret = AVERROR(ENOMEM);                      /* 记录内存不足 */
                goto the_end;                               /* 退出线程 */
            }
            graph->nb_threads = filter_nbthreads;           /* 按 -filter_threads 设置滤镜图内部线程数 */
            /*
             * 构建滤镜图：buffer 源参数取自当前帧（含 hw_frames_ctx），
             * buffersink 汇限定为 SDL 渲染器支持的纹理格式，并接入用户 -vf 表达式；
             * 成功后 is->in_video_filter / is->out_video_filter 被回填。
             */
            if ((ret = configure_video_filters(graph, is, vfilters_list ? vfilters_list[is->vfilter_idx] : NULL, frame)) < 0) {
                SDL_Event event;                            /* 构造一个 SDL 事件用于通知主循环 */
                event.type = FF_QUIT_EVENT;                 /* 自定义“退出”事件类型 */
                event.user.data1 = is;                      /* 事件携带 VideoState 指针 */
                SDL_PushEvent(&event);                      /* 投入 SDL 事件队列：主循环收到后退出，避免播放器停在无画面状态 */
                goto the_end;                               /* 本线程随之结束 */
            }
            filt_in  = is->in_video_filter;                 /* 缓存滤镜图入口（buffer 源） */
            filt_out = is->out_video_filter;                /* 缓存滤镜图出口（buffersink 汇） */
            last_w = frame->width;                          /* 记录新指纹：宽度 */
            last_h = frame->height;                         /* 记录新指纹：高度 */
            last_format = frame->format;                    /* 记录新指纹：像素格式 */
            last_serial = is->viddec.pkt_serial;            /* 记录新指纹：解码流水号 */
            last_vfilter_idx = is->vfilter_idx;             /* 记录新指纹：-vf 预设下标 */
            frame_rate = av_buffersink_get_frame_rate(filt_out);   /* 以滤镜输出帧率为准（fps/scale 等滤镜可能改变帧率） */
        }

        /* 把解码帧推入滤镜图源：硬解帧会在此触发滤镜图内部的格式协商与必要的帧下载 */
        ret = av_buffersrc_add_frame(filt_in, frame);
        if (ret < 0)                                        /* 源不接受该帧 */
            goto the_end;                                   /* 退出线程 */

        /* 循环取出滤镜图中所有就绪帧：一帧输入可能产出多帧（如 fps 滤镜）或 0 帧 */
        while (ret >= 0) {
            FrameData *fd;                                  /* 滤镜透传的原始包元数据指针 */

            is->frame_last_returned_time = av_gettime_relative() / 1000000.0;   /* 记录“开始向滤镜要帧”的时刻，用于估算滤镜延迟 */

            ret = av_buffersink_get_frame_flags(filt_out, frame, 0);   /* 从汇取一帧输出，写入复用的 frame */
            if (ret < 0) {                                  /* 取帧失败：EAGAIN 表示图中暂无输出，EOF 表示已冲刷完 */
                if (ret == AVERROR_EOF)                     /* EOF：解码器已送过 NULL 包且滤镜链已排空 */
                    is->viddec.finished = is->viddec.pkt_serial;   /* 记录该 serial 已完成，避免重复送 NULL 包（与音频线程一致） */
                ret = 0;                                    /* 归零后退出内层 while，外层 for 仍可处理下一个输入帧 */
                break;                                      /* 本轮无更多输出 */
            }

            fd = frame->opaque_ref ? (FrameData*)frame->opaque_ref->data : NULL;   /* 取出包位置等元数据，可能为 NULL */

            is->frame_last_filter_delay = av_gettime_relative() / 1000000.0 - is->frame_last_returned_time;   /* 本次滤镜处理耗时，供 get_video_frame 的提前丢帧判断使用 */
            if (fabs(is->frame_last_filter_delay) > AV_NOSYNC_THRESHOLD / 10.0)    /* 延迟异常（如调试断点造成的巨大间隔） */
                is->frame_last_filter_delay = 0;            /* 丢弃该离群值，避免污染丢帧决策 */
            tb = av_buffersink_get_time_base(filt_out);     /* pts 换算改用滤镜输出的时基（滤镜可能改写时基） */
            duration = (frame_rate.num && frame_rate.den ? av_q2d((AVRational){frame_rate.den, frame_rate.num}) : 0);   /* 帧率已知则 duration=1/帧率，否则 0 表示时长未知 */
            pts = (frame->pts == AV_NOPTS_VALUE) ? NAN : frame->pts * av_q2d(tb);   /* 转换为秒；无时间戳则为 NAN */
            ret = queue_picture(is, frame, pts, duration, fd ? fd->pkt_pos : -1, is->viddec.pkt_serial);   /* 把帧挂入 is->pictq，同时写入当前 serial 供显示端做代际校验 */
            av_frame_unref(frame);                          /* queue_picture 内部已 move_ref，此处兜底清空，保证下一轮取帧干净 */
            if (is->videoq.serial != is->viddec.pkt_serial) /* 入队期间发生 seek：包队列已换代 */
                break;                                      /* 放弃本代剩余输出，回到外层由 decoder 丢弃旧包并 flush */
        }

        if (ret < 0)                                        /* 内层循环遗留的致命错误 */
            goto the_end;                                   /* 退出并清理 */
    }
 the_end:                                                   /* 统一退出标签（原文带前导空格，保持逐字一致） */
    avfilter_graph_free(&graph);                            /* 释放本线程私有的视频滤镜图 */
    av_frame_free(&frame);                                  /* 释放复用的 AVFrame */
    return 0;                                               /* 无论何种路径退出，线程返回值固定为 0 */
}

/*
 * subtitle_thread —— 字幕解码线程（is->subpq 的唯一生产者）
 *
 * 作用：从 is->subtitleq 取包，解码为 AVSubtitle 直接写入 subpq 的槽位，
 *       并记录 pts、serial、字幕宽高与 uploaded 标志。显示端（video_refresh
 *       的字幕更新逻辑）会比较 sp->pts 与 is->vidclk.pts 以及
 *       start/end_display_time 来决定上屏还是隐藏。
 *
 * 参数：arg 为 VideoState*。返回 0（该线程不用错误码通知调用方）。
 *
 * 线程语义：
 *   - 与另两条线程不同，这里先 frame_queue_peek_writable 申请槽位再解码，
 *     因为 decoder_decode_frame 需要 AVSubtitle* 作为输出目标（avcodec 直接
 *     写到调用方给的地址上），所以必须“先有地方放，再让解码器写”。
 *   - 队列满时 peek_writable 阻塞；若期间队列被 abort 则返回 NULL，线程 return 0 退出。
 *   - 过期（serial 过期）数据的处理：包队列/解码器在 serial 变化时会 flush，
 *     本线程随后写出的帧携带新的 is->subdec.pkt_serial，显示端按 serial 不一致
 *     丢弃旧帧；解码结果不是位图格式（format != 0，如文本字幕）时直接
 *     avsubtitle_free 丢弃、不入队，因此不会占用也无需回退已申请的槽位计数。
 */
static int subtitle_thread(void *arg)                       /* 线程入口：字幕通路，三条解码线程中最简单的一条 */
{
    VideoState *is = arg;                                   /* 还原播放器全局状态 */
    Frame *sp;                                              /* 指向 subpq 中“可写槽位”的指针 */
    int got_subtitle;                                       /* 1 表示解码出一条字幕 */
    double pts;                                             /* 字幕显示时间戳（秒） */

    for (;;) {                                              /* 无限循环，靠队列 abort 或解码错误结束 */
        if (!(sp = frame_queue_peek_writable(&is->subpq)))  /* 先占一个可写槽：队列满则阻塞，abort 时返回 NULL */
            return 0;                                       /* 队列被中止，线程正常返回（未 push，不会污染队列） */

        /* 解码一条字幕：frame 传 NULL（不要视频/音频帧），sub 传槽位内的 AVSubtitle；返回 <0 表示 abort 或错误 */
        if ((got_subtitle = decoder_decode_frame(&is->subdec, NULL, &sp->sub)) < 0)
            break;                                          /* 跳出 for 循环，走函数末尾的统一返回 */

        pts = 0;                                            /* 默认时间戳 0，防止无 pts 的字幕携带未初始化值 */

        if (got_subtitle && sp->sub.format == 0) {          /* 取到字幕且格式为 0（ASS 位图字幕，ffplay 只渲染这种） */
            if (sp->sub.pts != AV_NOPTS_VALUE)              /* 字幕自带显示起始时间 */
                pts = sp->sub.pts / (double)AV_TIME_BASE;   /* 微秒转换为秒 */
            sp->pts = pts;                                  /* 写入槽位：显示端据此与视频主时钟比较 */
            sp->serial = is->subdec.pkt_serial;             /* 写入流水号：seek 后旧字幕会因 serial 不匹配被丢弃 */
            sp->width = is->subdec.avctx->width;            /* 字幕位图坐标系宽度（用于等比缩放到画面） */
            sp->height = is->subdec.avctx->height;          /* 字幕位图坐标系高度 */
            sp->uploaded = 0;                               /* 纹理尚未上传 GPU，显示时再上传 */

            /* now we can update the picture count */
            frame_queue_push(&is->subpq);                   /* 提交槽位并使可用字幕帧数 +1，显示端可见 */
        } else if (got_subtitle) {                          /* 解码出字幕但不是位图格式（例如文本字幕） */
            avsubtitle_free(&sp->sub);                      /* 释放解码器分配的字幕内存；不 push，槽位保持可复用 */
        }
    }
    return 0;                                               /* 解码错误或被 abort 后的统一返回值 */
}

/* 以下一行是原文件第 2351 行原有的注释行，属于紧随其后（2352 行起）的
 * update_sample_display 函数的说明；该函数本体不属于本分段（2125~2351），
 * 这里只按原样保留这条注释行以满足区间完整覆盖。 */
/* copy samples for viewing in editor window */
/* ==========================================================================
 * update_sample_display —— 波形/频谱可视化的采样缓存写入函数
 *
 * 作用：把一段已经解码（并且可能已经过 swr 重采样）的 16bit PCM 采样，
 *       追加拷贝进 VideoState 内部的环形数组 is->sample_array，供
 *       显示线程（show_audio 一类）绘制波形或频率柱状图使用。
 *
 * 参数：
 *   is            —— 播放器实例；使用其中的 sample_array（环形缓冲）、
 *                    sample_array_index（写游标）两个字段。
 *   samples       —— 源采样指针，元素类型固定为 short（即 AV_SAMPLE_FMT_S16
 *                    交错存储的采样）。调用方 sdl_audio_callback 传入的正是
 *                    本回调准备送往声卡的 is->audio_buf。
 *   samples_size  —— 源数据字节数，函数内部换算成 short 个数。
 *
 * 返回值：无。
 *
 * 并发与实时约束：
 *   本函数在 SDL 音频回调线程（高优先级、实时硬约束）中被调用，只做一次
 *   memcpy 级别的环形写入，没有锁、没有内存分配、没有 I/O，因此耗时可忽略，
 *   不会破坏音频回调的实时性要求。sample_array 与显示线程之间是"尽力而为"
 *   的弱一致关系：即使显示线程读到撕裂数据也只影响画面，不影响播放正确性，
 *   所以源码这里刻意不加锁。
 *   写入是覆盖式的（环形缓冲绕回后会覆盖最旧数据），因此可视化永远只反映
 *   最近 SAMPLE_ARRAY_SIZE 个采样的内容。
 * ========================================================================== */
static void update_sample_display(VideoState *is, short *samples, int samples_size)   /* 仅供可视化使用的采样拷贝入口，与音频输出路径解耦 */
{
    int size, len;   /* size=剩余待拷贝的 short 个数；len=本轮可写入环形缓冲的个数 */

    size = samples_size / sizeof(short);   /* 字节数换算为 16bit 采样个数 */
    while (size > 0) {   /* 环形写入循环：一次写入可能因到达数组尾部而被拆成两段 */
        len = SAMPLE_ARRAY_SIZE - is->sample_array_index;   /* 计算写游标到数组末尾的剩余空间 */
        if (len > size)   /* 尾部空间比剩余数据更多时，本轮只写剩余量 */
            len = size;   /* 收敛本轮拷贝量，避免越界 */
        memcpy(is->sample_array + is->sample_array_index, samples, len * sizeof(short));   /* 把采样拷入环形缓冲当前空闲段 */
        samples += len;   /* 源指针前进，指向尚未拷贝的数据 */
        is->sample_array_index += len;   /* 写游标前进 */
        if (is->sample_array_index >= SAMPLE_ARRAY_SIZE)   /* 游标触达数组末尾 */
            is->sample_array_index = 0;   /* 绕回头部，形成环形缓冲语义 */
        size -= len;   /* 扣减剩余待拷贝个数，直至归零退出循环 */
    }
}

/* ==========================================================================
 * synchronize_audio —— 音频作为"从钟"时的采样率微调纠正核心
 *
 * 作用：当主时钟不是音频钟（sync_type 为视频主钟 AV_SYNC_VIDEO_MASTER
 *       或外部钟 AV_SYNC_EXTERNAL_CLOCK）时，音频必须去追赶主钟。
 *       本函数针对"即将解码的这一个音频帧"，返回一个被调整过的期望采样数：
 *       要求比原始 nb_samples 更多  => 相当于把这段音频拉长（上采样），
 *       要求比原始 nb_samples 更少  => 相当于把这段音频压缩（下采样）。
 *       这样以"每帧微调一点点"的方式平滑地让 audio_clock 与主钟对齐，
 *       听感上不会像整帧丢弃/重复那样产生明显咔哒声。
 *
 * 参数：
 *   is         —— 播放器实例；读写 audio_diff_cum / audio_diff_avg_count /
 *                 audio_diff_threshold 等滑动平均状态。
 *   nb_samples —— 当前解码帧原本包含的每声道采样数。
 *
 * 返回值：期望的采样数 wanted_nb_samples，交由 audio_decode_frame 使用；
 *         未做纠正时等于入参 nb_samples。
 *
 * 滑动平均机制（AUDIO_DIFF_AVG_NB = 20）：
 *   audio_diff_cum 是一个一阶 IIR（指数加权）累加器：
 *       cum[n] = diff[n] + coef * cum[n-1]
 *   其中 coef = exp(log(0.01)/AUDIO_DIFF_AVG_NB)，含义是"经过 20 次采样后
 *   旧信息衰减到 1%"。真正的平均偏差由
 *       avg_diff = cum * (1 - coef)
 *   还原得到。前 AUDIO_DIFF_AVG_NB（20）次测量只累计不输出纠正量，
 *   目的是先让滤波器收敛，避免用一两个抖动值就乱调采样率。
 *   20 帧音频（典型 AAC 一帧 1024/48000 ≈ 21ms）大约对应 0.4 秒的观测窗口。
 *
 * 纠正幅度上限（SAMPLE_CORRECTION_PERCENT_MAX = 10）：
 *   期望采样数被 av_clip 限制在原始值的 ±10% 之内，即最多做 10% 的采样率
 *   偏移。这是音画同步与音质之间的折中：偏差再大也不能靠拉伸音频硬追，
 *   否则音调和时长会被听出来。更大的偏差留给 seek/flush 等手段处理。
 *
 * 并发：本函数由 SDL 音频回调线程调用，只碰音频自己那组 audio_diff_* 字段，
 *       与解码线程无共享写冲突；get_master_clock 读取的 other_clk 可能来自
 *       其它线程，这里容忍这种弱一致读（读到的最多是稍旧的时间戳）。
 * ========================================================================== */
/* return the wanted number of samples to get better sync if sync_type is video
 * or external master clock */
static int synchronize_audio(VideoState *is, int nb_samples)   /* 返回纠正后的期望采样数，实现"从钟"音频的速率微调 */
{
    int wanted_nb_samples = nb_samples;   /* 默认不做任何纠正，原样返回 */

    /* if not master, then we try to remove or add samples to correct the clock */
    if (get_master_sync_type(is) != AV_SYNC_AUDIO_MASTER) {   /* 音频自身是主钟时无需纠正，整段逻辑跳过 */
        double diff, avg_diff;   /* diff=本次瞬时偏差；avg_diff=滑动平均后的稳定偏差估计 */
        int min_nb_samples, max_nb_samples;   /* 单帧允许纠正后采样数的上下限（±10%） */

        diff = get_clock(&is->audclk) - get_master_clock(is);   /* 瞬时偏差 = 音频钟 - 主钟；>0 表示音频跑在前面需要放慢 */

        if (!isnan(diff) && fabs(diff) < AV_NOSYNC_THRESHOLD) {   /* 偏差有效且未超过"放弃同步"阈值(10s)才进入滤波与纠正 */
            is->audio_diff_cum = diff + is->audio_diff_avg_coef * is->audio_diff_cum;   /* 一阶 IIR 累加新的偏差样本 */
            if (is->audio_diff_avg_count < AUDIO_DIFF_AVG_NB) {   /* 采样次数不足 20 次，滤波器尚未收敛 */
                /* not enough measures to have a correct estimate */
                is->audio_diff_avg_count++;   /* 只累计计数，本帧不做纠正 */
            } else {
                /* estimate the A-V difference */
                avg_diff = is->audio_diff_cum * (1.0 - is->audio_diff_avg_coef);   /* 由累加器还原指数加权平均偏差 */

                if (fabs(avg_diff) >= is->audio_diff_threshold) {   /* 平均偏差超过可感知阈值(默认音频差 0.04s/视频 0.01s)才真正纠正 */
                    wanted_nb_samples = nb_samples + (int)(diff * is->audio_src.freq);   /* 按瞬时偏差折算成需要增/减的采样个数 */
                    min_nb_samples = ((nb_samples * (100 - SAMPLE_CORRECTION_PERCENT_MAX) / 100));   /* 纠正下限：最多少 10% 采样 */
                    max_nb_samples = ((nb_samples * (100 + SAMPLE_CORRECTION_PERCENT_MAX) / 100));   /* 纠正上限：最多多 10% 采样 */
                    wanted_nb_samples = av_clip(wanted_nb_samples, min_nb_samples, max_nb_samples);   /* 限幅，防止音调失真过大 */
                }
                /* 逐帧同步诊断日志（TRACE 级）：瞬时差、平均差、采样增量、当前音频 PTS 与阈值 */
                av_log(NULL, AV_LOG_TRACE, "diff=%f adiff=%f sample_diff=%d apts=%0.3f %f\n",
                        diff, avg_diff, wanted_nb_samples - nb_samples,
                        is->audio_clock, is->audio_diff_threshold);
            }
        } else {
            /* too big difference : may be initial PTS errors, so
               reset A-V filter */
            is->audio_diff_avg_count = 0;   /* 偏差无效或过大：清零滤波器计数 */
            is->audio_diff_cum       = 0;   /* 清零累计器，等下一轮重新收敛，避免被初始错误 PTS 污染 */
        }
    }

    return wanted_nb_samples;   /* 把（可能已纠正的）期望采样数交给调用方用于重采样 */
}

/* ==========================================================================
 * audio_decode_frame —— 音频回调侧的"取帧 + 重采样"状态机
 *
 * 作用：被 SDL 音频回调 sdl_audio_callback 调用，产出一块可直接写入声卡
 *       的 PCM 数据（放在 is->audio_buf / is->audio_buf1），并返回其字节数。
 *
 * 分片消费模型（关键设计）：
 *   一次本函数调用只处理 sampq 中的"一个解码帧"，但声卡本次回调需要的字节数
 *   可能大于、也远小于这一帧的字节数。因此引入三个游标：
 *     is->audio_buf        —— 当前正在消费的 PCM 数据起始地址
 *     is->audio_buf_size   —— 这块数据的总字节数（本函数返回值）
 *     is->audio_buf_index  —— 已经拷给声卡的偏移量
 *   于是：
 *     · 一次回调可能消费多个 frame 的一部分（每次 buf_index 走到 size 时再次
 *       调用本函数换下一帧）；
 *     · 一个 frame 也可能跨越多次回调被分多次消费（audio_write_buf_size 记录
 *       剩余量，用于推算音频钟位置）。
 *   本函数自身不推进 audio_buf_index，它只负责"换一块新的 audio_buf"。
 *
 * 返回值：成功时返回本块可播放数据的字节数（重采样后为 resampled_data_size）；
 *         返回负值表示"这次没有数据"，调用方据此输出静音。
 *
 * 实时约束：
 *   运行在 SDL 音频回调线程，属于实时硬约束上下文：不得长时间阻塞、不得做
 *   网络/磁盘 I/O。取帧时 sampq 为空只允许短暂自旋等待（见下方 _WIN32 分支，
 *   上限是一个半缓冲时长），超时立刻返回 -1 让声卡先放静音，避免回调卡死
 *   造成整个音频设备线程挂起。内存只用 av_fast_malloc 增量复用 audio_buf1。
 *
 * 与同步机制的关系：
 *   · 调用 synchronize_audio 得到 wanted_nb_samples，通过 swr_set_compensation
 *     让重采样器增/删输入采样，从而把 audio_clock 拉向主钟；
 *   · 结束时用 af->pts 更新 audio_clock（该帧的结束时刻）与 audio_clock_serial
 *     （串号），供回调据此 set_clock_at 推算当前播放位置；
 *   · 通过 serial 与 is->audioq.serial 比较，自动丢弃 seek/flush 之前的陈旧帧。
 * ========================================================================== */
/**
 * Decode one audio frame and return its uncompressed size.
 *
 * The processed audio frame is decoded, converted if required, and
 * stored in is->audio_buf, with size in bytes given by the return
 * value.
 */
static int audio_decode_frame(VideoState *is)   /* 回调侧取一帧解码音频并重采样为设备格式，返回字节数 */
{
    int data_size, resampled_data_size;   /* data_size=解码帧原始字节数；resampled_data_size=重采样后字节数 */
    av_unused double audio_clock0;   /* 保存更新前的 audio_clock，仅供 DEBUG 打印对比用 */
    int wanted_nb_samples;   /* 同步纠正后希望得到的每声道采样数 */
    Frame *af;   /* 指向从 sampq 取出的解码帧槽位（队列所有，不能自行释放） */

    if (is->paused)   /* 暂停时不产出新数据，让声卡缓冲区逐渐耗尽后自然消音 */
        return -1;   /* 负值 -> 调用方输出静音 */

    /* ----------------------------------------------------------------------
     * 取帧循环：从 sampq（解码后的帧队列）中挑出一个串号有效的帧。
     * 串号(serial)不等说明该帧属于 seek 之前的旧数据，直接跳过丢弃。
     * _WIN32 分支是 Windows 平台的特殊保护：音频驱动回调过于频繁/提前，
     * 队列短暂为空时最多自旋等待"半个缓冲时长"，超时则返回静音，
     * 绝不在实时回调线程里无限阻塞。
     * -------------------------------------------------------------------- */
    do {
#if defined(_WIN32)   /* 仅 Windows 平台编译的空队列自旋保护分支 */
        while (frame_queue_nb_remaining(&is->sampq) == 0) {   /* 队列暂无可读帧时进入有限自旋 */
            if ((av_gettime_relative() - audio_callback_time) > 1000000LL * is->audio_hw_buf_size / is->audio_tgt.bytes_per_sec / 2)   /* 已等待超过半个硬件缓冲时长(微秒) */
                return -1;   /* 超时放弃，本轮回调输出静音，避免阻塞实时音频线程 */
            av_usleep (1000);   /* 睡 1ms 再查，给解码线程一点推进时间 */
        }
#endif
        if (!(af = frame_queue_peek_readable(&is->sampq)))   /* 取第一个已写完、可安全读的帧（不移动游标） */
            return -1;   /* 仍然没有可读帧 -> 返回静音 */
        frame_queue_next(&is->sampq);   /* 游标前移，正式消费该槽位 */
    } while (af->serial != is->audioq.serial);   /* 串号与包队列当前串号不一致则说明是 seek 前的旧帧，继续丢弃 */

    /* 计算解码帧原始 PCM 所占字节数（align=1 表示按字节对齐，不额外补边） */
    data_size = av_samples_get_buffer_size(NULL, af->frame->ch_layout.nb_channels,
                                           af->frame->nb_samples,
                                           af->frame->format, 1);

    wanted_nb_samples = synchronize_audio(is, af->frame->nb_samples);   /* 询问同步模块：这一帧希望输出多少采样（可能 ±10%） */

    /* ----------------------------------------------------------------------
     * 重采样上下文重建判定：只要解码帧的采样格式 / 通道布局 / 采样率 三者
     * 任一与 audio_src 记录的上一次不一致，或者本帧需要采样数纠正但当前没有
     * swr 上下文，就必须销毁并重建 swr_ctx。
     * audio_src 描述"输入侧"参数，audio_tgt 描述"输出侧（声卡）"参数。
     * -------------------------------------------------------------------- */
    if (af->frame->format        != is->audio_src.fmt            ||   /* 采样格式变化，例如 S16 -> FLTP */
        av_channel_layout_compare(&af->frame->ch_layout, &is->audio_src.ch_layout) ||   /* 通道布局变化（返回 0 才表示相同） */
        af->frame->sample_rate   != is->audio_src.freq           ||   /* 采样率变化，例如 44100 -> 48000 */
        (wanted_nb_samples       != af->frame->nb_samples && !is->swr_ctx)) {   /* 需要做采样纠正但还没有重采样器可用 */
        int ret;   /* 承接 swr_alloc_set_opts2 的返回码 */
        swr_free(&is->swr_ctx);   /* 先释放旧的转换上下文，避免参数残留 */
        /* 按"目标格式 <- 源格式"新建上下文：目标来自 audio_tgt(声卡)，源来自当前帧 */
        ret = swr_alloc_set_opts2(&is->swr_ctx,
                            &is->audio_tgt.ch_layout, is->audio_tgt.fmt, is->audio_tgt.freq,
                            &af->frame->ch_layout, af->frame->format, af->frame->sample_rate,
                            0, NULL);
        if (ret < 0 || swr_init(is->swr_ctx) < 0) {   /* 分配或初始化重采样器失败 */
            /* 打印源/目标的采样率、格式名、通道数，方便定位不支持的转换组合 */
            av_log(NULL, AV_LOG_ERROR,
                   "Cannot create sample rate converter for conversion of %d Hz %s %d channels to %d Hz %s %d channels!\n",
                    af->frame->sample_rate, av_get_sample_fmt_name(af->frame->format), af->frame->ch_layout.nb_channels,
                    is->audio_tgt.freq, av_get_sample_fmt_name(is->audio_tgt.fmt), is->audio_tgt.ch_layout.nb_channels);
            swr_free(&is->swr_ctx);   /* 回收半成品上下文，保持状态干净 */
            return -1;   /* 本轮无法产出数据 -> 静音 */
        }
        if (av_channel_layout_copy(&is->audio_src.ch_layout, &af->frame->ch_layout) < 0)   /* 把"输入侧"通道布局记录下来 */
            return -1;   /* 深拷贝失败（内存不足）直接放弃本帧 */
        is->audio_src.freq = af->frame->sample_rate;   /* 记录输入侧采样率 */
        is->audio_src.fmt = af->frame->format;   /* 记录输入侧采样格式，三者共同用于下一次的快速判等 */
    }

    /* ----------------------------------------------------------------------
     * 分支一：存在 swr_ctx —— 需要格式/采样率转换（含同步纠正）。
     * out_count 按目标采样率折算并额外预留 256 个采样余量，
     * 以容纳重采样器内部延迟与补偿窗口。
     * swr_set_compensation 是关键：告诉重采样器"输入按 delta 个采样增删，
     * 总输出目标为 samples 个"，由 swr 以平滑方式吃掉/补齐采样，
     * 这就是 synchronize_audio 计算出的纠正量真正落到波形的地方。
     * -------------------------------------------------------------------- */
    if (is->swr_ctx) {
        const uint8_t **in = (const uint8_t **)af->frame->extended_data;   /* 输入平面指针数组（兼容 planar 多平面） */
        uint8_t **out = &is->audio_buf1;   /* 输出只写进 audio_buf1 这一块（interleaved 单平面） */
        int out_count = (int64_t)wanted_nb_samples * is->audio_tgt.freq / af->frame->sample_rate + 256;   /* 目标侧预计输出采样数 + 256 安全余量 */
        int out_size  = av_samples_get_buffer_size(NULL, is->audio_tgt.ch_layout.nb_channels, out_count, is->audio_tgt.fmt, 0);   /* 输出缓冲区所需字节数 */
        int len2;   /* swr_convert 实际输出的每声道采样数 */
        if (out_size < 0) {   /* 参数不合法导致字节数计算失败 */
            av_log(NULL, AV_LOG_ERROR, "av_samples_get_buffer_size() failed\n");   /* 记录失败原因 */
            return -1;   /* 本轮回调输出静音 */
        }
        if (wanted_nb_samples != af->frame->nb_samples) {   /* 只有确实需要增/删采样时才设置补偿 */
            /* delta=需要增(+)或删(-)的目标侧采样数；samples=纠正后的总输出采样数 */
            if (swr_set_compensation(is->swr_ctx, (wanted_nb_samples - af->frame->nb_samples) * is->audio_tgt.freq / af->frame->sample_rate,
                                        wanted_nb_samples * is->audio_tgt.freq / af->frame->sample_rate) < 0) {
                av_log(NULL, AV_LOG_ERROR, "swr_set_compensation() failed\n");   /* 补偿参数被拒绝 */
                return -1;   /* 放弃本帧，输出静音 */
            }
        }
        av_fast_malloc(&is->audio_buf1, &is->audio_buf1_size, out_size);   /* 增量复用输出缓冲，避免实时线程频繁 free/malloc */
        if (!is->audio_buf1)   /* 扩容失败 */
            return AVERROR(ENOMEM);   /* 返回内存不足错误码，调用方按负值走静音 */
        len2 = swr_convert(is->swr_ctx, out, out_count, in, af->frame->nb_samples);   /* 执行重采样：一次喂入整帧 nb_samples 个输入采样 */
        if (len2 < 0) {   /* 转换报错 */
            av_log(NULL, AV_LOG_ERROR, "swr_convert() failed\n");   /* 记录转换失败 */
            return -1;   /* 输出静音 */
        }
        if (len2 == out_count) {   /* 输出恰好填满缓冲，说明可能有采样被滞留在 swr 内部缓冲中 */
            av_log(NULL, AV_LOG_WARNING, "audio buffer is probably too small\n");   /* 提示缓冲可能偏小 */
            if (swr_init(is->swr_ctx) < 0)   /* 重置内部缓冲以丢弃积压，防止延迟持续累积 */
                swr_free(&is->swr_ctx);   /* 重置失败则干脆释放，退回"不转换"路径 */
        }
        is->audio_buf = is->audio_buf1;   /* 把重采样结果暴露给回调：本块数据即 audio_buf1 */
        resampled_data_size = len2 * is->audio_tgt.ch_layout.nb_channels * av_get_bytes_per_sample(is->audio_tgt.fmt);   /* 采样数 × 通道数 × 每样本字节 = 本块字节数 */
    } else {
        /* ------------------------------------------------------------------
         * 分支二：无需转换 —— 解码帧本身就是声卡格式，直接零拷贝引用
         * 解码帧自己的缓冲区。注意其生命周期依赖 Frame 队列槽位，
         * 在下一次 frame_queue_next 覆盖之前必须已被回调消费完毕。
         * ---------------------------------------------------------------- */
        is->audio_buf = af->frame->data[0];   /* 直接指向解码帧的平面 0（交错 PCM） */
        resampled_data_size = data_size;   /* 字节数即原始帧大小 */
    }

    audio_clock0 = is->audio_clock;   /* 暂存旧值，仅用于 DEBUG 打印前后差值 */
    /* update the audio clock with the pts */
    if (!isnan(af->pts))   /* 该帧带有效 PTS */
        is->audio_clock = af->pts + (double) af->frame->nb_samples / af->frame->sample_rate;   /* 音频钟推进到"该帧播放结束"的时刻 = PTS + 帧时长 */
    else
        is->audio_clock = NAN;   /* 无 PTS 时置为 NAN，上层据此转为用系统时间/静音估算 */
    is->audio_clock_serial = af->serial;   /* 时钟串号与帧串号绑定，seek 后可识别时钟数据是否过期 */
#ifdef DEBUG   /* 仅定义 DEBUG 宏时编译的诊断输出 */
    {
        static double last_clock;   /* 上一次打印的音频钟，用于观察推进量是否合理 */
        /* 调试输出：本帧音频钟推进量、当前钟、更新前的钟 */
        printf("audio: delay=%0.3f clock=%0.3f clock0=%0.3f\n",
               is->audio_clock - last_clock,
               is->audio_clock, audio_clock0);
        last_clock = is->audio_clock;   /* 记录本轮值供下次比较 */
    }
#endif
    return resampled_data_size;   /* 返回本次产出、可写入声卡的字节数 */
}

/* prepare a new audio buffer */
/* ==========================================================================
 * sdl_audio_callback —— SDL 音频设备的回调，整个音频输出的实时心脏
 *
 * 作用：由 SDL/音频驱动在其线程中以固定节奏调用，要求每次在严格的时间窗内
 *       把 len 字节 PCM 填进 stream。这里完成三件事：
 *   1) 记录 audio_callback_time（本轮回调发生的单调时钟时刻，微秒）；
 *   2) 循环调用 audio_decode_frame 直至填满 stream —— 这就是"分片消费"：
 *      audio_buf 用完就换下一块（可能换多次），一块没用完则只拷走一部分，
 *      剩余量留在 audio_buf_index 之后等下一次回调继续消费；
 *   3) 推进 audclk 时钟，并在外部钟存在时把音频钟同步给 extclk。
 *
 * 参数：
 *   opaque —— 传入的 VideoState * 播放器实例（SDL userdata）。
 *   stream —— 需要被填充的声卡输出缓冲，格式固定 AUDIO_S16SYS。
 *   len    —— 需要填充的字节数。
 *
 * 返回值：无（SDL 回调无返回值，任何失败都表现为"填静音"）。
 *
 * 实时硬约束（务必理解）：
 *   · 本函数绝对不可以长时间阻塞：驱动会在两次 period 之间等待，超时即产生
 *     断续/咔哒（underrun）。所以解码取帧用有限自旋 + 超时返回静音的策略。
 *   · 不调用 video_refresh：视频刷新定时器 timer_callback 是独立的一条路径，
 *     本回调只负责推进 audclk 与 extclk 这两个"音频侧"时钟，
 *     真正的视频显示节奏由 show_frame / 定时器驱动。
 *   · 静音与音量：若已静音、无数据或音量为最大则直接 memcpy 快速路径；
 *     否则先 memset 清零再 SDL_MixAudioFormat 按音量叠加（混音方式实现音量）。
 *
 * 与同步机制的关系：
 *   SDL 驱动通常按"两个 period"工作，因此此刻真正在响的采样大约是
 *       audio_clock - (2*audio_hw_buf_size + audio_write_buf_size)/bytes_per_sec
 *   减去 2 个硬件缓冲和"已备好但尚未送出"的软件残余量，才是耳朵正在听到的
 *   时刻；用 set_clock_at 以 audio_callback_time 为基准锚定 audclk，
 *   之后 get_clock 会按系统时间线性外推，直到下一次回调再修正。
 * ========================================================================== */
static void sdl_audio_callback(void *opaque, Uint8 *stream, int len)   /* SDL 实时回调：填充满一段声卡缓冲并推进音频时钟 */
{
    VideoState *is = opaque;   /* 还原播放器实例 */
    int audio_size, len1;   /* audio_size=新产出一块数据的字节数；len1=本轮实际拷贝到声卡的字节数 */

    audio_callback_time = av_gettime_relative();   /* 记录本次回调的单调时刻，用于超时判断与时钟锚定 */

    while (len > 0) {   /* 只要声卡缓冲还没填满就继续供给数据 */
        if (is->audio_buf_index >= is->audio_buf_size) {   /* 当前这块 audio_buf 已被消费干净 */
           audio_size = audio_decode_frame(is);   /* 换下一帧：解码/重采样产出新的 audio_buf */
           if (audio_size < 0) {
                /* if error, just output silence */
               is->audio_buf = NULL;   /* 取不到数据：标记为无数据，后续走静音分支 */
               is->audio_buf_size = SDL_AUDIO_MIN_BUFFER_SIZE / is->audio_tgt.frame_size * is->audio_tgt.frame_size;   /* 造一段"最小缓冲长度"的静音，按整帧对齐避免半帧 */
           } else {
               if (is->show_mode != SHOW_MODE_VIDEO)   /* 波形/矩形/频带三种音频可视化模式下 */
                   update_sample_display(is, (int16_t *)is->audio_buf, audio_size);   /* 把即将播出的采样送入可视化环形缓冲 */
               is->audio_buf_size = audio_size;   /* 记录新数据块长度 */
           }
           is->audio_buf_index = 0;   /* 消费游标归零，从头开始供给新块 */
        }
        len1 = is->audio_buf_size - is->audio_buf_index;   /* 本块还剩多少字节可供 */
        if (len1 > len)   /* 剩余量超过本次声卡需求量 */
            len1 = len;   /* 截断为本次需求量 —— 本帧的一部分留待下次回调继续消费 */
        if (!is->muted && is->audio_buf && is->audio_volume == SDL_MIX_MAXVOLUME)   /* 未静音、有数据、且音量为最大：无需混音 */
            memcpy(stream, (uint8_t *)is->audio_buf + is->audio_buf_index, len1);   /* 快速路径：直接整段覆盖输出缓冲 */
        else {
            memset(stream, 0, len1);   /* 先把输出清零，静音或衰减都以此为底 */
            if (!is->muted && is->audio_buf)   /* 未静音且确实有数据时才叠加音量 */
                SDL_MixAudioFormat(stream, (uint8_t *)is->audio_buf + is->audio_buf_index, AUDIO_S16SYS, len1, is->audio_volume);   /* 按 audio_volume 比例混入，实现音量控制 */
        }
        len -= len1;   /* 扣减还需填充的字节数 */
        stream += len1;   /* 输出指针前进 */
        is->audio_buf_index += len1;   /* 数据块消费游标前进 */
    }
    is->audio_write_buf_size = is->audio_buf_size - is->audio_buf_index;   /* 记录"已备好但尚未送出"的软件残余字节，用于推算真实发声位置 */
    /* Let's assume the audio driver that is used by SDL has two periods. */
    if (!isnan(is->audio_clock)) {   /* 音频钟有效时才推进时钟，NAN 时保持不动以免污染外推 */
        /* 锚定音频钟：减去 2 个硬件 period 与本软件残余对应的时长，得到"耳朵正在听到"的时刻 */
        set_clock_at(&is->audclk, is->audio_clock - (double)(2 * is->audio_hw_buf_size + is->audio_write_buf_size) / is->audio_tgt.bytes_per_sec, is->audio_clock_serial, audio_callback_time / 1000000.0);
        sync_clock_to_slave(&is->extclk, &is->audclk);   /* 外部钟跟随音频钟一起平移，保证两者切换时不跳变 */
    }
}

/* ==========================================================================
 * audio_open —— 打开 SDL 音频设备并协商出实际可用的音频参数
 *
 * 作用：向 SDL 申请一个 S16 交错、指定通道布局与采样率的输出设备；
 *       被拒绝时按预设的降级表逐级回退（先减通道，再降采样率），
 *       最终把驱动"实际采纳"的参数写回 audio_hw_params（即 audio_tgt），
 *       后续所有重采样都以这份参数为目标。
 *
 * 参数：
 *   opaque                 —— 传给回调的 userdata，实际是 VideoState*。
 *   wanted_channel_layout  —— 期望的通道布局，函数内可能被就地改写为设备实际布局。
 *   wanted_sample_rate     —— 期望采样率。
 *   audio_hw_params        —— 输出参数：fmt/freq/ch_layout/frame_size/bytes_per_sec。
 *
 * 返回值：成功返回 SDL 给出的缓冲总字节数 spec.size（即 audio_hw_buf_size，
 *         用于回调里推算 2 个 period 的时长）；失败返回 -1。
 *
 * 缓冲大小计算：
 *   wanted_spec.samples = max(SDL_AUDIO_MIN_BUFFER_SIZE,
 *                             2 << log2(freq / SDL_AUDIO_MAX_CALLBACKS_PER_SEC))
 *   即"每个回调周期需要的帧数"向上取到 2 的幂再乘 2（双缓冲/双 period）。
 *   SDL_AUDIO_MAX_CALLBACKS_PER_SEC 越大 -> 缓冲越小 -> 延迟越低但越容易 underrun；
 *   越小 -> 缓冲越大 -> 更稳但音画延迟更高。这一行就是延迟/稳定性的旋钮。
 *   SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_CHANNELS_CHANGE 表示
 *   允许驱动改采样率与通道数，但格式必须仍是 AUDIO_S16SYS，否则视为不支持。
 *
 * 并发：在解码/媒体线程 stream_component_open 中被调用，执行期间音频回调尚未
 *       启动（设备未打开），因此对 audio_tgt 的写入是安全的。
 * ========================================================================== */
static int audio_open(void *opaque, AVChannelLayout *wanted_channel_layout, int wanted_sample_rate, struct AudioParams *audio_hw_params)   /* 申请 SDL 音频设备，协商失败则沿降级表回退重试 */
{
    SDL_AudioSpec wanted_spec, spec;   /* wanted_spec=向 SDL 提出的期望规格；spec=SDL 实际采纳的规格 */
    const char *env;   /* 承接环境变量 SDL_AUDIO_CHANNELS 的强制覆盖值 */
    static const int next_nb_channels[] = {0, 0, 1, 6, 2, 6, 4, 6};   /* 通道数降级映射表：索引为当前通道数，值为下一次尝试的通道数，0 表示该级已无路可退 */
    static const int next_sample_rates[] = {0, 44100, 48000, 96000, 192000};   /* 采样率降级表，从低到高排列 */
    int next_sample_rate_idx = FF_ARRAY_ELEMS(next_sample_rates) - 1;   /* 指向采样率表末端的游标，稍后回退到首个 >= 期望值的档位 */
    int wanted_nb_channels = wanted_channel_layout->nb_channels;   /* 备份原始期望通道数，降级重试后需要恢复它 */

    env = SDL_getenv("SDL_AUDIO_CHANNELS");   /* 允许用环境变量强行指定通道数（调试/特殊声卡适配） */
    if (env) {   /* 环境变量存在则完全覆盖用户布局 */
        wanted_nb_channels = atoi(env);   /* 文本转整数通道数 */
        av_channel_layout_uninit(wanted_channel_layout);   /* 释放原有布局描述 */
        av_channel_layout_default(wanted_channel_layout, wanted_nb_channels);   /* 用纯数量生成默认布局 */
    }
    if (wanted_channel_layout->order != AV_CHANNEL_ORDER_NATIVE) {   /* 自定义(order=custom)布局 SDL 无法表达，需要拍平 */
        av_channel_layout_uninit(wanted_channel_layout);   /* 释放原布局 */
        av_channel_layout_default(wanted_channel_layout, wanted_nb_channels);   /* 退化为"只记录通道数"的原生布局 */
    }
    wanted_nb_channels = wanted_channel_layout->nb_channels;   /* 拍平后重新读取通道数，作为降级恢复基准 */
    wanted_spec.channels = wanted_nb_channels;   /* 填入期望通道数 */
    wanted_spec.freq = wanted_sample_rate;   /* 填入期望采样率 */
    if (wanted_spec.freq <= 0 || wanted_spec.channels <= 0) {   /* 参数明显非法 */
        av_log(NULL, AV_LOG_ERROR, "Invalid sample rate or channel count!\n");   /* 报错说明非法参数 */
        return -1;   /* 直接失败，不做无意义的重试 */
    }
    while (next_sample_rate_idx && next_sample_rates[next_sample_rate_idx] >= wanted_spec.freq)   /* 从高往低扫描，定位首个不低于期望采样率的档位 */
        next_sample_rate_idx--;   /* 游标左移，最终停在最接近且可用的降级起点 */
    wanted_spec.format = AUDIO_S16SYS;   /* 采样格式固定为本地字节序 16bit 有符号整数，这是全代码假定的输出格式 */
    wanted_spec.silence = 0;   /* 静音值 0，即无声为数字零 */
    wanted_spec.samples = FFMAX(SDL_AUDIO_MIN_BUFFER_SIZE, 2 << av_log2(wanted_spec.freq / SDL_AUDIO_MAX_CALLBACKS_PER_SEC));   /* 由每秒回调次数推算每次回调帧数，取 2 的幂并翻倍，且不低于最小缓冲 */
    wanted_spec.callback = sdl_audio_callback;   /* 注册实时回调函数 */
    wanted_spec.userdata = opaque;   /* 把 VideoState* 作为回调透传参数 */
    /* 打开设备；失败则按"先降通道、再降采样率"的策略循环重试，直到用尽所有组合 */
    while (!(audio_dev = SDL_OpenAudioDevice(NULL, 0, &wanted_spec, &spec, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_CHANNELS_CHANGE))) {
        av_log(NULL, AV_LOG_WARNING, "SDL_OpenAudio (%d channels, %d Hz): %s\n",
               wanted_spec.channels, wanted_spec.freq, SDL_GetError());
        wanted_spec.channels = next_nb_channels[FFMIN(7, wanted_spec.channels)];   /* 查表换到下一个候选通道数（超过 7 做钳制） */
        if (!wanted_spec.channels) {   /* 通道降级已无路可走（表中值为 0） */
            wanted_spec.freq = next_sample_rates[next_sample_rate_idx--];   /* 改为降一档采样率 */
            wanted_spec.channels = wanted_nb_channels;   /* 通道数恢复为原始期望值重新尝试 */
            if (!wanted_spec.freq) {   /* 采样率表也用尽（取到 0） */
                /* 所有通道×采样率组合都失败，宣告音频打开彻底失败 */
                av_log(NULL, AV_LOG_ERROR,
                       "No more combinations to try, audio open failed\n");
                return -1;   /* 上层将放弃音频流输出 */
            }
        }
        av_channel_layout_default(wanted_channel_layout, wanted_spec.channels);   /* 让期望通道布局与新的尝试参数保持一致 */
    }
    if (spec.format != AUDIO_S16SYS) {   /* 驱动返回了非 S16 的格式，后续混音/重采样假设全部失效 */
        /* 明确拒绝不受支持的输出格式 */
        av_log(NULL, AV_LOG_ERROR,
               "SDL advised audio format %d is not supported!\n", spec.format);
        return -1;   /* 打开失败 */
    }
    if (spec.channels != wanted_spec.channels) {   /* 驱动实际给的通道数与请求不同，需要重新协商布局 */
        av_channel_layout_uninit(wanted_channel_layout);   /* 释放旧布局 */
        av_channel_layout_default(wanted_channel_layout, spec.channels);   /* 按驱动实际通道数重建布局 */
        if (wanted_channel_layout->order != AV_CHANNEL_ORDER_NATIVE) {   /* 驱动给的通道数连默认布局都无法表达 */
            /* 报告该通道数不受支持 */
            av_log(NULL, AV_LOG_ERROR,
                   "SDL advised channel count %d is not supported!\n", spec.channels);
            return -1;   /* 放弃该设备参数 */
        }
    }

    audio_hw_params->fmt = AV_SAMPLE_FMT_S16;   /* 目标采样格式定为 S16（与 AUDIO_S16SYS 对应的 FFmpeg 侧枚举） */
    audio_hw_params->freq = spec.freq;   /* 目标采样率取驱动实际采纳值，后续 swr 以它为目标 */
    if (av_channel_layout_copy(&audio_hw_params->ch_layout, wanted_channel_layout) < 0)   /* 深拷贝最终通道布局到目标参数 */
        return -1;   /* 拷贝失败（内存不足）视为打开失败 */
    audio_hw_params->frame_size = av_samples_get_buffer_size(NULL, audio_hw_params->ch_layout.nb_channels, 1, audio_hw_params->fmt, 1);   /* 一个采样帧(全通道各一个采样)的字节数，用于整帧对齐 */
    audio_hw_params->bytes_per_sec = av_samples_get_buffer_size(NULL, audio_hw_params->ch_layout.nb_channels, audio_hw_params->freq, audio_hw_params->fmt, 1);   /* 每秒字节数，是时长<->字节换算的唯一基准 */
    if (audio_hw_params->bytes_per_sec <= 0 || audio_hw_params->frame_size <= 0) {   /* 换算结果非法 */
        av_log(NULL, AV_LOG_ERROR, "av_samples_get_buffer_size failed\n");   /* 报告字节数计算失败 */
        return -1;   /* 无法进行任何时长换算，直接失败 */
    }
    return spec.size;   /* 返回 SDL 实际缓冲总字节数，调用方存为 audio_hw_buf_size 供时钟推算 */
}

/* ============================================================================
   段 11：源文件 ffplay.c 第 2649 行至第 2875 行（含两端）的中文详注版本。
   本段包含四个函数：
     1) create_hwaccel          —— 创建硬件加速设备上下文（AVHWDeviceContext）
     2) stream_component_open   —— ffplay 中最大的初始化函数之一，按流类型
                                   完成“选解码器 -> 打开解码器 -> 装配队列与
                                   线程 -> 配置滤镜 -> 打开音频设备”的全过程
     3) decode_interrupt_cb     —— 给 AVFormatContext 用的中断回调，实现可中断 IO
     4) stream_has_enough_packets / is_realtime —— 读线程的反压判据与实时流判定
   说明：本段只做注释，未改动任何一条语句、缩进、空行与原有注释。
   与播放流程的关系：stream_component_open 由读线程 read_thread 在
   avformat_find_stream_info 之后（以及运行期用户按 t/快捷键切换流时）调用，
   它把 AVFormatContext 里的一条 AVStream “接通”到一条完整的解码流水线；
   本段末尾的 2875 行注释属于下一个函数 read_thread，仅作为区间边界保留。
   ========================================================================== */

/* ----------------------------------------------------------------------------
   create_hwaccel —— 为视频解码器创建硬件加速设备上下文

   作用：当用户通过命令行 -hwaccel 指定了硬件加速后端（例如 vaapi、vdpau、
         cuda、dxva2、qsv、vulkan 等）时，构造一个 AVHWDeviceContext 的缓冲
         引用，交给调用方挂到 AVCodecContext.hw_device_ctx 上，使解码器可以
         在 GPU 上解码并把硬件帧（AVFrame->data 指向 hw_frames_ctx 缓冲）
         直接交给 Vulkan 渲染器显示，避免一次显存到内存的下载拷贝。

   参数：device_ctx —— 输出型二级指针。函数返回 0 时，*device_ctx 持有新建
                       （或派生）的设备上下文引用；返回错误时为 NULL。

   返回值：0 成功（包括“未要求硬件加速”这一视为成功的情形）；
           负数 AVERROR 表示失败，调用方 stream_component_open 会 goto fail
           放弃整个流的打开。

   资源装配顺序与协商策略（本版本 ffplay 的特殊之处）：
     步骤 A：未指定 -hwaccel 则直接返回 0，即纯软件解码，不建任何设备对象；
     步骤 B：用 av_hwdevice_find_type_by_name 把用户给的字符串协商成枚举
             AVHWDeviceType，识别不出就返回 ENOTSUP；
     步骤 C：本版本的显示后端是 Vulkan 渲染器（vk_renderer），硬件解码要能
             零共享显存，必须先有渲染器；没有渲染器直接判 ENOTSUP；
     步骤 D：优先“派生”（derive）—— 从 Vulkan 已有的设备对象派生出目标类型，
             这样解码设备与显示设备指向同一 GPU/同一驱动上下文；
     步骤 E：只有当派生返回 ENOSYS（该组合不支持派生）时，才退化为
             “独立创建”目标类型设备，此时解码与显示不再共享显存，需要额外拷贝。
   注意：派生失败的其他错误（如驱动不支持该类型）视为硬失败，不做兜底重试。
   -------------------------------------------------------------------------- */
static int create_hwaccel(AVBufferRef **device_ctx) /* 入参 device_ctx 为输出型指针，用于回传设备上下文引用 */
{                                                    /* 函数体开始：以下局部变量均无需初始化即进入协商流程 */
    enum AVHWDeviceType type;                       /* 协商得到的硬件设备类型枚举 */
    int ret;                                        /* 各步骤返回值暂存 */
    AVBufferRef *vk_dev;                            /* Vulkan 渲染器内部硬件设备引用，派生的来源 */

    *device_ctx = NULL;                             /* 先清空输出，保证所有失败路径下调用方拿到 NULL 而非野指针 */

    if (!hwaccel)                                   /* 用户未通过 -hwaccel 指定任何硬件加速后端 */
        return 0;                                   /* 视为“无需硬件加速”，以成功返回，后续走纯软解 */

    type = av_hwdevice_find_type_by_name(hwaccel);  /* 名称协商：把 vaapi/vdpau/cuda/dxva2/qsv/vulkan 等字符串映射为 AVHWDeviceType */
    if (type == AV_HWDEVICE_TYPE_NONE)              /* 名称拼错或该类型未编译进本次构建 */
        return AVERROR(ENOTSUP);                    /* 返回不支持，整个流打开将失败并回落到错误提示 */

    if (!vk_renderer) {                             /* 显示侧未启用 Vulkan 渲染器（未使用 -vulkan 渲染路径） */
        av_log(NULL, AV_LOG_ERROR, "Vulkan renderer is not available\n"); /* 明确报错：没有渲染器就无法共享 GPU 设备 */
        return AVERROR(ENOTSUP);                    /* 本版本只支持以 vulkan 为派生根，故此处直接判不支持 */
    }

    ret = vk_renderer_get_hw_dev(vk_renderer, &vk_dev); /* 从渲染器取出其持有的 AVHWDeviceContext 引用，作为派生源 */
    if (ret < 0)                                    /* 渲染器未能提供设备对象 */
        return ret;                                 /* 原样上抛错误码，不做兜底 */

    ret = av_hwdevice_ctx_create_derived(device_ctx, type, vk_dev, 0); /* 关键协商：从 vulkan 设备派生出目标类型，达成同一 GPU 零拷贝共享 */
    if (!ret)                                       /* 派生成功（返回 0） */
        return 0;                                   /* device_ctx 已被填充并持有引用，直接结束 */

    if (ret != AVERROR(ENOSYS))                     /* 不是“该派生组合不支持”而是真实故障（如驱动/参数错误） */
        return ret;                                 /* 视为硬失败，避免用错误配置继续解码 */

    av_log(NULL, AV_LOG_WARNING, "Derive %s from vulkan not supported.\n", hwaccel); /* 提示：该类型无法从 vulkan 派生，将退化为独立设备 */
    ret = av_hwdevice_ctx_create(device_ctx, type, NULL, NULL, 0); /* 兜底路径：独立创建目标类型设备（不共享显示端显存，可能多一次帧拷贝） */
    return ret;                                     /* 返回独立创建设备上下文的成败给调用方 */
}

/* open a given stream. Return 0 if OK */
/* ----------------------------------------------------------------------------
   stream_component_open —— 打开（接通）一条媒体流，ffplay 最核心的装配函数

   作用：把 AVFormatContext 中下标为 stream_index 的 AVStream 变成一条可用的
         解码流水线。它一次性完成六件事：
           (1) 由 codecpar 复制出 AVCodecContext 并设置 pkt_timebase；
           (2) 选择解码器（先按 codec_id 自动匹配，再按命令行强制指定的
               解码器名覆盖），并把 lowres、fast、线程数等参数落到 opts；
           (3) 视频流额外协商硬件加速设备上下文（create_hwaccel）；
           (4) avcodec_open2 真正打开解码器，并用 check_avoptions 检查是否
               有未被消费的下层选项；
           (5) 按音频/视频/字幕三大分支，分别绑定 is->xxx_stream 与
               is->xxx_st，配置滤镜图、打开音频设备，装配并启动解码线程；
           (6) 统一在 out 标签处释放本次函数持有的临时资源。

   参数：is          —— 全局播放状态（VideoState），含 ic、三个 PacketQueue、
                        三个 FrameQueue、三个 Decoder、时钟与音频缓冲等；
         stream_index —— ic->streams 中的下标，由调用方（read_thread 用
                        av_find_best_stream 选出的最佳流，或运行期切流）给出。

   返回值：0 表示该流已成功打开并启动了工作线程；负数表示失败（此时
           avctx 会在 fail 标签被释放，调用方需自行处理 is->xxx_stream 仍为 -1）。

   调用关系：read_thread 中依次调用三次（音频、视频、字幕），见源文件
   3046、3051、3057 行；stream_open 中由用户按键切流时调用，见 3378 行。

   重要装配顺序（顺序不可调换，理解本函数即理解 ffplay 的线程模型）：
     解码器 avctx 建立  ->  avcodec_open2 打开  ->  音频分支先建滤镜图与音频
     设备  ->  decoder_init（把 avctx 与对应的 PacketQueue 绑定进 Decoder，
     并分配 pkt、复位 serial/start_pts）  ->  decoder_start（内部先
     packet_queue_start 把队列标记为 running，再 SDL_CreateThread 启动
     audio_thread/video_thread/subtitle_thread）->  线程从 PacketQueue 取包、
     解码后写入由 frame_queue_init 预先建好的 FrameQueue（sampq/pictq/subpq，
     它们在主线程 stream_open 之前就已创建，见源文件 3253 至 3258 行）。
     也就是说：PacketQueue 由读线程（生产者）填充，Decoder 线程是消费者兼
     FrameQueue 的生产者，显示/音频回调则是 FrameQueue 的消费者。
   -------------------------------------------------------------------------- */
static int stream_component_open(VideoState *is, int stream_index) /* 打开 is->ic 中第 stream_index 条流 */
{                                                    /* 函数体开始：先做“建上下文+选解码器+打开”，再按媒体类型装配流水线 */
    AVFormatContext *ic = is->ic;                   /* 解引用缓存：容器上下文，含所有 AVStream */
    AVCodecContext *avctx;                          /* 本流新建的解码器上下文，成功后所有权交给 Decoder，失败时在 fail 处释放 */
    const AVCodec *codec;                           /* 最终选定的解码器描述结构 */
    const char *forced_codec_name = NULL;           /* 命令行 -c:a/-c:v/-c:s 强制指定的解码器名，默认为空表示自动匹配 */
    AVDictionary *opts = NULL;                      /* 传给 avcodec_open2 的选项字典，同时兼作“未消费选项”的检查载体 */
    int sample_rate;                                /* 音频滤镜输出端实际协商出的采样率，仅音频分支使用 */
    AVChannelLayout ch_layout = { 0 };              /* 音频滤镜输出端实际声道布局，零初始化以便在 out 处安全 uninit */
    int ret = 0;                                    /* 统一的返回码 */
    int stream_lowres = lowres;                     /* 从全局 -lowres 复制一份，因为下面要按解码器能力裁剪而不改全局值 */

    if (stream_index < 0 || stream_index >= ic->nb_streams) /* 下标越界保护（例如某类流不存在时索引为 -1） */
        return -1;                                  /* 直接返回 -1，注意此路径尚未分配 avctx，无需清理 */

    avctx = avcodec_alloc_context3(NULL);           /* 先分配一个空解码上下文，参数稍后从 codecpar 拷贝 */
    if (!avctx)                                     /* 内存不足 */
        return AVERROR(ENOMEM);                     /* 尚未分配其他资源，可直接返回 */

    ret = avcodec_parameters_to_context(avctx, ic->streams[stream_index]->codecpar); /* 把探测阶段得到的 codecpar（编码 id、分辨率、采样率、extradata 等）灌进 avctx */
    if (ret < 0)                                    /* 参数拷贝失败（常见于 extradata 分配失败） */
        goto fail;                                  /* 走 fail 统一释放 avctx */
    avctx->pkt_timebase = ic->streams[stream_index]->time_base; /* 设置包时间基，解码器据此换算帧 pts 与码率相关量 */

    codec = avcodec_find_decoder(avctx->codec_id);  /* 第一次选择：按 codec_id 找默认解码器（这是缺省优先级最低的一层） */

    /* 按媒体类型分别记录“最后打开的该类型流下标”，并取出该类型对应的强制解码器名。
       last_audio_stream 等用于错误恢复与切流提示；forced_codec_name 体现了命令行
       指定解码器的优先级：-c:a 覆盖 audio_codec_name，-c:v 覆盖 video_codec_name，
       -c:s 覆盖 subtitle_codec_name；只要该名字非空，下面就会用
       avcodec_find_decoder_by_name 覆盖上一步按 id 找到的默认解码器，
       若指定名不存在则本流打开失败（不会静默回落到默认解码器）。
       三个 case 故意不共用 is->xxx_st 赋值，因为真正的流指针绑定要到后面
       各自的成功分支（switch 的 AUDIO/VIDEO/SUBTITLE 分支）里才做，此处
       仅做“选择与记账”，以免打开失败时留下悬空的流指针。 */
    switch(avctx->codec_type){                      /* 三分支各自的“记账”：记录该类型最后打开的流下标，并取出对应的强制解码器名 */
        case AVMEDIA_TYPE_AUDIO   : is->last_audio_stream    = stream_index; forced_codec_name =    audio_codec_name; break;          /* 音频：下标记入 last_audio_stream，强制名取 -c:a / -acodec 的 audio_codec_name */
        case AVMEDIA_TYPE_SUBTITLE: is->last_subtitle_stream = stream_index; forced_codec_name = subtitle_codec_name; break;          /* 字幕：下标记入 last_subtitle_stream，强制名取 -c:s / -scodec 的 subtitle_codec_name */
        case AVMEDIA_TYPE_VIDEO   : is->last_video_stream    = stream_index; forced_codec_name =    video_codec_name; break;          /* 视频：下标记入 last_video_stream，强制名取 -c:v / -vcodec 的 video_codec_name */
    }                                               /* 数据流等其他类型不匹配任何 case，forced_codec_name 保持为 NULL 即沿用自动匹配结果 */
    if (forced_codec_name)                          /* 用户显式指定了解码器名，优先级高于按 id 的自动匹配 */
        codec = avcodec_find_decoder_by_name(forced_codec_name); /* 按名字精确匹配；失败会返回 NULL，形成“指定错名即打不开流”的严格语义 */
    if (!codec) {                                   /* 无论自动匹配还是强制匹配都没拿到解码器 */
        if (forced_codec_name) av_log(NULL, AV_LOG_WARNING,      /* 区分两种失败原因分别提示，便于用户排查 -c 参数拼写 */
                                      "No codec could be found with name '%s'\n", forced_codec_name); /* 场景一：指定的解码器名不存在（未编译或名字错误） */
        else                   av_log(NULL, AV_LOG_WARNING,      /* 场景二：没有该 codec_id 对应的解码器 */
                                      "No decoder could be found for codec %s\n", avcodec_get_name(avctx->codec_id)); /* 打印可读的编解码器名，例如 aac/h264 */
        ret = AVERROR(EINVAL);                      /* 用无效参数错误码标记“选择解码器失败” */
        goto fail;                                  /* 释放 avctx 后返回 */
    }

    /* 低分辨率解码（-lowres）能力裁剪：lowres 表示按 2 的幂次降采样解码以省 CPU。
       每个解码器有 max_lowres 上限，请求值必须裁剪到能力范围内，否则
       avcodec_open2 会直接失败；随后写回 avctx->lowres 并同时作为字典项
       下发（见下面 av_dict_set_int），因为部分解码器通过选项而非字段读取。 */
    avctx->codec_id = codec->id;                    /* 若被强制名替换过，这里把 avctx 的 codec_id 同步为实际使用的解码器 id */
    if (stream_lowres > codec->max_lowres) {        /* 请求的 lowres 超出该解码器能力 */
        av_log(avctx, AV_LOG_WARNING, "The maximum value for lowres supported by the decoder is %d\n", /* 告知用户实际支持的上限 */
                codec->max_lowres);                 /* 打印 max_lowres 的具体数值 */
        stream_lowres = codec->max_lowres;          /* 把请求值裁剪到能力上限，而不是报错退出 */
    }
    avctx->lowres = stream_lowres;                  /* 裁剪后的 lowres 写入解码上下文字段 */

    if (fast)                                       /* 用户指定了 -fast */
        avctx->flags2 |= AV_CODEC_FLAG2_FAST;       /* 允许解码器采用非比特精确的快速路径（常见于配合 lowres 使用） */

    /* 从全局 codec_opts（-codec_opts 与 -<codecname> 形式的选项集合）中筛选出
       “适用于本容器/本流/本解码器”的选项子集，追加写入 opts。这一步是 ffmpeg
       统一的分层选项协商：容器级选项会覆盖流级，流级会覆盖解码器级。 */
    ret = filter_codec_opts(codec_opts, avctx->codec_id, ic,    /* 输入：全部编解码选项集合，以及当前容器/流/解码器三元上下文 */
                            ic->streams[stream_index], codec, &opts, NULL); /* 输出：过滤后的 opts（NULL 表示不按元数据再过滤一层） */
    if (ret < 0)                                    /* 选项解析失败 */
        goto fail;                                  /* 统一走 fail，释放 avctx 与 opts */

    if (!av_dict_get(opts, "threads", NULL, 0))     /* 用户没有显式指定线程数时才设默认值，保证用户参数优先 */
        av_dict_set(&opts, "threads", "auto", 0);   /* 线程数交给 libavcodec 依据 CPU 核数自动决定帧/片级多线程 */
    if (stream_lowres)                              /* 仅当确实启用 lowres 时才下发选项，避免无谓覆盖 */
        av_dict_set_int(&opts, "lowres", stream_lowres, 0); /* 以整型选项形式下发 lowres，与上面的字段设置形成双保险 */

    av_dict_set(&opts, "flags", "+copy_opaque", AV_DICT_MULTIKEY); /* 追加解码标志 copy_opaque：让解码器保留并透传 AVFrame 的 opaque_ref，硬件帧与滤镜图传递元数据时需要 */

    /* 硬件加速只针对视频流协商：音频/字幕不涉及 GPU 帧，创建设备毫无意义。
       成功时 create_hwaccel 会把设备引用直接写入 avctx->hw_device_ctx，
       之后 avcodec_open2 会据此与解码器协商 hw_configs 中的像素格式
       （如 AV_PIX_FMT_VAAPI / DXVA2 / CUDA / QSV / VULKAN）。 */
    if (avctx->codec_type == AVMEDIA_TYPE_VIDEO) {  /* 仅视频分支进入硬件加速协商 */
        ret = create_hwaccel(&avctx->hw_device_ctx); /* 直接写入 avctx 的 hw_device_ctx 字段，生命周期随 avctx */
        if (ret < 0)                                /* 设备创建或派生失败 */
            goto fail;                              /* 该视频流打开失败（不会自动降级为软解，由调用方决定是否继续） */
    }

    /* 真正打开解码器：内部完成能力协商、内部缓冲分配、多线程上下文创建、
       硬件像素格式与 hw_frames_ctx 的选定。传入 opts 后，被消费的键会从
       opts 中被移除，因此下面可用 check_avoptions 检测“写了但没人用”的选项。 */
    if ((ret = avcodec_open2(avctx, codec, &opts)) < 0) { /* 打开失败则 ret 为负，进入统一失败清理 */
        goto fail;                                  /* 此时 avctx 仍归本函数所有，由 fail 标签释放 */
    }
    ret = check_avoptions(opts);                    /* 检查 opts 中是否残留未被任何一层消费的选项，有则报错（防拼错的选项被静默忽略） */
    if (ret < 0)                                    /* 存在无法识别的遗留选项 */
        goto fail;                                  /* 注意：此时 avctx 已成功打开，仍按 fail 路径整体放弃本流 */

    /* 至此解码器就绪。以下 switch 是三种媒体类型差异最大的地方：
         音频：需要“滤镜图 + 音频设备 + 同步阈值 + 解码线程 + 解除播放暂停”，
               是三个分支中最长的一条，因为 ffplay 的音频是主时钟；
         视频：只需绑定流指针 + 解码线程，滤镜图在 video_thread 内按帧尺寸
               变化时惰性重建（见源文件 video_thread），故此处最简短；
         字幕：只需绑定流指针 + 解码线程，输出 AVSubtitle 到 subpq；
         其他类型：default 分支什么都不做，但仍会走后面的 goto out 返回 0。
       三个分支共同遵循 decoder_init -> decoder_start 的装配顺序：先绑定
       avctx 与 PacketQueue（init），再把队列置为 running 并创建线程（start）；
       目标 FrameQueue（sampq/pictq/subpq）在更外层已由 frame_queue_init 建好，
       本函数不再重复初始化，只负责 Decoder 侧与线程侧。 */
    is->eof = 0;                                    /* 清除流结束标记，重开流（如切流）后时钟与读线程需要重新工作 */
    ic->streams[stream_index]->discard = AVDISCARD_DEFAULT; /* 恢复该流的正常解包（之前可能被 AVDISCARD_ALL 丢弃过） */
    switch (avctx->codec_type) {                    /* 第二次按类型分支，这次是“资源装配”分支 */
    case AVMEDIA_TYPE_AUDIO:                         /* ========== 音频分支：先建滤镜图，再开音频设备 ========== */
        {
            AVFilterContext *sink;                  /* 音频滤镜图末端 abuffersink 节点，用于读取滤镜输出格式 */

            /* 用刚打开的解码器实际参数填写音频滤镜源（abuffer）的输入描述。
               audio_filter_src 是三元组（采样率、声道布局、采样格式），必须与
               解码输出一致，否则滤镜图校验会失败。注意此处必须在
               configure_audio_filters 之前赋值 —— 顺序是本分支的关键。 */
            is->audio_filter_src.freq           = avctx->sample_rate;   /* 输入采样率取自 avctx，而非容器 codecpar，因为解码器可能改写 */
            ret = av_channel_layout_copy(&is->audio_filter_src.ch_layout, &avctx->ch_layout); /* 深拷贝声道布局（内部可能持有自定义 u.map 表） */
            if (ret < 0)                            /* 布局拷贝内存不足 */
                goto fail;                          /* 此时滤镜图尚未创建，只需释放 avctx 与 ch_layout */
            is->audio_filter_src.fmt            = avctx->sample_fmt;    /* 输入采样格式（如 fltp/s16p），决定 abuffer 的 sample_fmt */
            if ((ret = configure_audio_filters(is, afilters, 0)) < 0)   /* 建立 agraph：ffplay_abuffer 到 用户 afilters（-af）到 ffplay_abuffersink；末参数 0 表示“不强制输出为当前设备格式”，让滤镜自行协商 */
                goto fail;                          /* 滤镜图建立失败则整个音频流打开失败 */
            sink = is->out_audio_filter;            /* 取末端 abuffersink，它携带了协商后的输出格式 */
            sample_rate    = av_buffersink_get_sample_rate(sink);        /* 读出滤镜输出的采样率，作为打开音频设备的目标采样率 */
            ret = av_buffersink_get_ch_layout(sink, &ch_layout);         /* 读出滤镜输出的声道布局，写入本函数局部 ch_layout */
            if (ret < 0)                            /* 读取失败 */
                goto fail;                          /* 统一清理：avctx 会被释放（所有权仍在 avctx 字段） */
        }

        /* prepare audio output */
        if ((ret = audio_open(is, &ch_layout, sample_rate, &is->audio_tgt)) < 0) /* 用滤镜输出格式打开 SDL 音频设备；不能更晚，因为 audio_thread 一启动就会向 sampq 写样本并依赖 audio_tgt */
            goto fail;                              /* 设备打开失败（如无可用的采样率/声道组合） */
        is->audio_hw_buf_size = ret;                /* audio_open 的返回值在这里“复用”为硬件缓冲字节数，供同步阈值计算 */
        is->audio_src = is->audio_tgt;              /* 初始时把源格式设为等于目标格式，sdl_audio_callback 里再按解码实际输出纠正 */
        is->audio_buf_size  = 0;                    /* SDL 回调使用的输出缓冲长度清零 */
        is->audio_buf_index = 0;                    /* 输出缓冲已消费偏移清零 */

        /* init averaging filter */
        is->audio_diff_avg_coef  = exp(log(0.01) / AUDIO_DIFF_AVG_NB);  /* 一阶低通系数：使 AUDIO_DIFF_AVG_NB 次平均后收敛到 1% 权重，抑制抖动 */
        is->audio_diff_avg_count = 0;               /* 平均计数器复位（重开流时必须复位，否则会带着旧流的均值） */
        /* since we do not have a precise anough audio FIFO fullness,
           we correct audio sync only if larger than this threshold */
        is->audio_diff_threshold = (double)(is->audio_hw_buf_size) / is->audio_tgt.bytes_per_sec; /* 阈值 = 硬件缓冲容量折算成秒；偏差小于它就不做同步纠正，避免频繁伸缩音频 */

        is->audio_stream = stream_index;            /* 正式登记音频流下标，此后各处用 is->audio_stream >= 0 判断“有音频” */
        is->audio_st = ic->streams[stream_index];   /* 绑定音频 AVStream 指针，供读线程反压判断与解码线程取 time_base */

        /* 装配顺序第 1 步：decoder_init —— memset 清零 Decoder，分配 d->pkt，
           绑定解码上下文 avctx、包队列 &is->audioq，以及 empty_queue_cond
           （这里复用 is->continue_read_thread 条件变量，用于队列被消费空时
           唤醒被反压阻塞的读线程）。注意 init 不启动任何线程。 */
        if ((ret = decoder_init(&is->auddec, avctx, &is->audioq, is->continue_read_thread)) < 0) /* 失败仅有内存不足一种可能 */
            goto fail;                              /* 线程尚未创建，可安全释放 avctx */
        if (is->ic->iformat->flags & AVFMT_NOTIMESTAMPS) { /* 像 raw video、cvs 等无时间戳的容器，包里没有 pts */
            is->auddec.start_pts = is->audio_st->start_time;      /* 用流起始时间作为pts起点，由解码线程按样本数累加推算 pts */
            is->auddec.start_pts_tb = is->audio_st->time_base;    /* 同时给出该起点的时间基，保证换算到秒正确 */
        }
        /* 装配顺序第 2 步：decoder_start —— 内部先 packet_queue_start(&is->audioq)
           把队列置为 running（使 packet_queue_get 不再直接返回 -1），再
           SDL_CreateThread(audio_thread, "audio_decoder", is) 创建解码线程。
           此处用 goto out 而不是 goto fail，因为 avctx 的所有权已经移交给
           Decoder 和后台线程，绝不能在这里释放，否则会 use-after-free。 */
        if ((ret = decoder_start(&is->auddec, audio_thread, "audio_decoder", is)) < 0) /* 线程创建失败（系统资源不足） */
            goto out;                               /* 有意跳过 avcodec_free_context，保护已移交所有权的 avctx */
        SDL_PauseAudioDevice(audio_dev, 0);         /* 解除 SDL 设备暂停，音频回调 sdl_audio_callback 开始被系统拉取播放 */
        break;                                      /* 音频分支结束，跳到函数尾的 goto out 统一返回 */
    case AVMEDIA_TYPE_VIDEO:                         /* ========== 视频分支：最精简，滤镜在 video_thread 内惰性建立 ========== */
        is->video_stream = stream_index;            /* 登记视频流下标 */
        is->video_st = ic->streams[stream_index];   /* 绑定视频 AVStream，video_thread 会读它的 time_base 与 attached_pic */

        /* 装配顺序同音频：先 decoder_init 绑定 viddec 与 &is->videoq，
           再 decoder_start 启动 video_thread。目标 FrameQueue 是 is->pictq，
           已在 stream_open 前由 frame_queue_init 建好。视频分支不做
           configure_video_filters、不建 hwdevice 之外的任何设备操作：
           视频滤镜图由 video_thread 在发现帧尺寸/格式变化时才重建，
           这样可以在流内分辨率变化时自动适配。 */
        if ((ret = decoder_init(&is->viddec, avctx, &is->videoq, is->continue_read_thread)) < 0) /* 初始化视频解码器结构并绑定视频包队列 */
            goto fail;                              /* 失败则释放 avctx 返回 */
        if ((ret = decoder_start(&is->viddec, video_thread, "video_decoder", is)) < 0) /* 启动视频解码线程（内含视频滤镜图的惰性构建） */
            goto out;                               /* 同样跳过 avctx 释放，所有权已移交 */
        is->queue_attachments_req = 1;              /* 请求读线程把封面图（attached_pic，如音乐内嵌专辑封面）压入 videoq，见源文件 3120 行附近 */
        break;                                      /* 视频分支结束，随后走 goto out，不释放已移交的 avctx */
    case AVMEDIA_TYPE_SUBTITLE:                      /* ========== 字幕分支：只装配队列与线程 ========== */
        is->subtitle_stream = stream_index;         /* 登记字幕流下标 */
        is->subtitle_st = ic->streams[stream_index]; /* 绑定字幕 AVStream */

        /* 字幕与前两者的差异：解码输出是 AVSubtitle 而非 AVFrame，写入
           is->subpq；不打开任何设备、不建滤镜图（字幕渲染滤镜在
           video_thread 显示阶段叠加）。装配顺序仍为 init 后 start。 */
        if ((ret = decoder_init(&is->subdec, avctx, &is->subtitleq, is->continue_read_thread)) < 0) /* 初始化字幕解码器结构并绑定字幕包队列 */
            goto fail;                              /* 失败则释放 avctx 返回 */
        if ((ret = decoder_start(&is->subdec, subtitle_thread, "subtitle_decoder", is)) < 0) /* 启动字幕解码线程 */
            goto out;                               /* 跳过 avctx 释放，避免与后台线程竞争 */
        break;                                      /* 字幕分支结束，随后走 goto out 返回 */
    default:                                         /* 数据流、未知类型等：不装配任何流水线 */
        break;                                       /* 什么都不做，随后仍会 goto out 并返回 0 */
    }
    goto out;                                       /* 正常路径：跳过 fail 标签，绝不释放已移交所有权的 avctx */

fail:                                                /* 失败出口标签：仅在解码器所有权尚未移交前跳到这里，释放 avctx */
    avcodec_free_context(&avctx);                   /* 失败路径统一释放解码上下文（同时释放其持有的 extradata 等） */
out:                                                 /* 统一出口标签：释放本函数局部资源（声道布局与选项字典）后返回 */
    av_channel_layout_uninit(&ch_layout);           /* 释放局部声道布局内部内存（对零初始化结构是安全的空操作） */
    av_dict_free(&opts);                            /* 释放选项字典；被 avcodec_open2 消费的键此时已被移除 */

    return ret;                                     /* 返回整体成败：0 表示该流已可用且解码线程已运行 */
}

/* ----------------------------------------------------------------------------
   decode_interrupt_cb —— AVFormatContext 的中断回调

   作用：libavformat 在每次网络/文件 IO 前后都会调用该回调；返回非 0 即
         立刻中断当前阻塞操作（av_read_frame、avformat_open_input、
         avformat_seek_file 等都会感知）。这是 ffplay 能够“秒退”的关键：
         用户按 q 或关闭窗口时 stream_close 把 is->abort_request 置 1，
         正在阻塞在网络读上的 read_thread 会立即收到 EIO/AVERROR_EXIT。

   参数：ctx —— 注册时通过 AVFormatContext.interrupt_callback.opaque 传入，
                这里实际是 VideoState 指针（见源文件 2912 行注册处）。

   返回值：is->abort_request 的当前值，非 0 表示“请立即中断”。
   -------------------------------------------------------------------------- */
static int decode_interrupt_cb(void *ctx)           /* 入参 ctx 实为 VideoState 指针，由 opaque 透传 */
{                                                    /* 函数体开始：只做一次字段读取，无任何资源分配 */
    VideoState *is = ctx;                           /* 还原为播放状态结构 */
    return is->abort_request;                       /* 直接把中止标志作为中断条件返回 */
}

/* ----------------------------------------------------------------------------
   stream_has_enough_packets —— 读线程反压（backpressure）判据

   作用：read_thread 用它决定“缓冲已经够多了，先别再读包”，配合
         MAX_QUEUE_SIZE 与 SDL_CondWaitTimeout 形成 ffplay 的流控。
         只要有一条流“还没吃饱”，本函数就返回 0，读线程继续读。

   参数：st       —— 对应的 AVStream（可能为 NULL，当该类流不存在时）；
         stream_id —— 该类流的索引（is->audio_stream 等），-1 表示不存在；
         queue    —— 该类流对应的 PacketQueue（audioq/videoq/subtitleq）。

   返回值：非 0 表示这条流“够了/不用管”，四个条件按短路顺序求值：
     条件 1：stream_id < 0 —— 该类流根本没打开，视为“永远满足”，否则会
             因为 st 为 NULL 而崩在下面的 st->disposition（短路顺序保护了 st）。
     条件 2：queue->abort_request —— 正在退出，无需再读。
     条件 3：disposition 含 AV_DISPOSITION_ATTACHED_PIC —— 封面图流是一次性
             的，不存在持续缓冲需求，直接视为满足。
     条件 4：包数超过 MIN_FRAMES（25）并且“总时长未知或已累计超过 1 秒”
             —— 即同时满足数量与时长两个维度才认为缓冲足够；对无时长信息的
             流（duration 为 0）则只要数量够就放行。

   注意：本函数要求三个流同时返回真，读线程才会暂停 10ms（见源文件
   3131 至 3141 行），所以任一缺失的流用条件 1 返回真才不会卡住整体读取。
   -------------------------------------------------------------------------- */
static int stream_has_enough_packets(AVStream *st, int stream_id, PacketQueue *queue) { /* 三个参数分别对应“流”“流索引”“包队列”，st 允许为 NULL */
    return stream_id < 0 ||                          /* 条件一：该类流未打开（索引 -1），当作已满足，同时短路保护后续的 st 解引用 */
           queue->abort_request ||                   /* 条件二：队列被要求中止，退出中不必再读 */
           (st->disposition & AV_DISPOSITION_ATTACHED_PIC) || /* 条件三：内嵌封面图流是一次性的，无需持续缓冲 */
           queue->nb_packets > MIN_FRAMES && (!queue->duration || av_q2d(st->time_base) * queue->duration > 1.0); /* 条件四：包数大于 25，且队列累计时长未知或已超过 1 秒，两个维度都够才算缓冲充足 */
}

/* ----------------------------------------------------------------------------
   is_realtime —— 判定输入是否为实时（推流/直播类）源

   作用：read_thread 用它设置 is->realtime（见源文件 2990 行）。实时源的
         典型特征是：不应按文件方式做流控缓冲与 seek，包也没有可靠的
         起始/结束时间。ffplay 据此调整读线程的行为（例如不把队列填满、
         避免因缓冲不足而误判 EOF），并在显示端弱化对时间戳的依赖。

   参数：s —— 已完成 avformat_open_input 的容器上下文，此时 iformat 与
             （多数情况下）url 均已可用。

   返回值：1 表示实时源，0 表示普通可随机访问的文件/渐进流。

   判定依据（两段式，覆盖面由宽到窄）：
     第一段：按 demuxer 名字匹配 rtp / rtsp / sdp，这三者天生是实时协议；
     第二段：只在确实有自定义 IO 上下文（s->pb 非空）时，检查 URL 前缀
             rtp: 或 udp: —— 这类裸 UDP 收流场景 demuxer 名字可能不是上面三种。
   补充说明：本仓库这一判定函数只显式列了网络实时协议；dshow、v4l2、
   avfoundation 等采集设备在本版本中不在此列表内，它们靠自身
   AVFMT_FLAG 与探测结果被处理，判断实时性时不要以为本函数是唯一依据。
   -------------------------------------------------------------------------- */
static int is_realtime(AVFormatContext *s)          /* 入参 s 为已打开输入的容器上下文 */
{                                                    /* 函数体开始：两段独立的字符串匹配判定 */
    if(   !strcmp(s->iformat->name, "rtp")          /* 依据一之一：解复用器为 rtp，实时包流 */
       || !strcmp(s->iformat->name, "rtsp")         /* 依据一之二：解复用器为 rtsp，实时会话 */
       || !strcmp(s->iformat->name, "sdp")          /* 依据一之三：解复用器为 sdp，会话描述同样按实时处理 */
    )                                                /* 第一个 if 的条件右括号（与上面的三个 strcmp 共同构成完整条件） */
        return 1;                                   /* 命中协议名，判定为实时源 */

    if(s->pb && (   !strncmp(s->url, "rtp:", 4)     /* 依据二：存在自定义 AVIOContext，且 URL 以 rtp: 开头（裸 RTP 收流） */
                 || !strncmp(s->url, "udp:", 4)     /* 或者 URL 以 udp: 开头，典型为 UDP 裸流/组播 */
                )                                    /* strncmp 分组内部的收尾括号 */
    )                                                /* 第二个 if 的条件右括号 */
        return 1;                                   /* 命中 URL 前缀，同样判定为实时源 */
    return 0;                                       /* 两段都未命中，按普通非实时输入处理 */
}

/* this thread gets the stream from the disk or the network */
/* ==========================================================================
 * read_thread —— ffplay 的解复用（demux）主线程，也是整个播放器的"总调度中枢"
 * 与三个 PacketQueue（audioq / videoq / subq）唯一的"生产者"。
 *
 * 本线程承担的职责链条（本文件区间 2876~3079 覆盖"打开输入 → 选流 → 开组件 →
 * 进入主循环"的前半段）：
 *   1) avformat_open_input 打开容器，avformat_find_stream_info 探测每条流的编解码参数；
 *   2) 依据命令行 -ast/-vst/-sst（wanted_stream_spec）与 av_find_best_stream 选出
 *      音频/视频/字幕三条"最佳流"，把流索引写入 st_index[]；
 *   3) 对选中的流调用 stream_component_open，创建解码线程（decoder_decode_frame）、
 *      视频/字幕/音频渲染线程，并把对应 Queue 初始化好；
 *   4) 之后进入 for(;;) 主循环，用 av_read_frame 不断取 AVPacket，按 pkt->stream_index
 *      分发到 audioq / videoq / subq（packet_queue_put），供各消费者线程取用；
 *   5) 处理 seek（av_seek_frame/avformat_seek_file + flush 队列 + serial++）、EOF、
 *      循环播放（loop）、卡住检测（is_stalled）等控制流。
 *
 * 与其他线程的协作要点：
 *   - 反压（back-pressure）：packet_queue_put 在队列达到 max_size / nb_packets 上限时
 *     不会阻塞本线程，而是置 is->continue_read_thread = 0 并 return 0；本线程在循环
 *     顶部检测到该标志后，会在 is->empty_queue_cond 上条件等待，直到解码/渲染线程消费
 *     数据后 packet_queue_get 触发 broadcast 把它唤醒。这样"读得慢"而不是"堵死锁"。
 *   - seek 一致性：seek 时先 packet_queue_flush + flush_packet_queue 清空三个队列，
 *     再 av_seek_frame，然后把 is->videoq.serial / audioq.serial / subq.serial 各自 ++。
 *     serial 是"代际编号"，凡 packet 携带的 serial 与队列当前 serial 不一致，下游一律
 *     丢弃（flush 后残留包、旧解码帧全部作废），从而保证 seek 前后画面/声音不错位。
 *   - 中断：所有阻塞式 AVIO/解码调用都会周期性回调 decode_interrupt_cb，该回调检查
 *     is->abort_request，因此用户退出（Ctrl-C / 关窗口）能立即打断本线程。
 * ========================================================================== */
static int read_thread(void *arg) /* 函数入口：作为 SDL 线程被 stream_open 创建，arg 实为 VideoState* */
{
    VideoState *is = arg;                                       /* 由 stream_open 通过 SDL_CreateThread 传入的播放器全局状态 */
    AVFormatContext *ic = NULL;                                 /* 解复用上下文，稍后 avformat_open_input 会填充并可能替换指针 */
    int err, i, ret;                                            /* err: 库调用返回值；i: 循环变量；ret: 本函数返回值/开流结果 */
    int st_index[AVMEDIA_TYPE_NB];                              /* 各媒体类型（video/audio/subtitle...）最终选定的流下标，-1 表示未选 */
    AVPacket *pkt = NULL;                                       /* 主循环复用的收包对象，整个线程生命周期内只分配一次 */
    int64_t stream_start_time;                                  /* 起始时间基准的绝对值（AV_TIME_BASE 单位），用于计算播放区间判断 */
    char metadata_description[96];                              /* 存放 metadata 更新时打印用的一行描述文本（如 title=... artist=...） */
    int pkt_in_play_range = 0;                                  /* 标记"是否至少有一个包落在 -ss/-t 指定的播放区间内"，全不在则报错退出 */
    const AVDictionaryEntry *t;                                 /* 遍历容器 metadata 时使用的临时条目指针 */
    SDL_mutex *wait_mutex = SDL_CreateMutex();                  /* 专供本线程 SDL_CondSignal/ConditionWait 使用的伴生互斥锁（不参与数据保护） */
    int scan_all_pmts_set = 0;                                  /* 记录是否由本函数临时设置了 scan_all_pmts，便于打开成功后回滚，避免污染 format_opts */
    int64_t pkt_ts;                                             /* 最近一个包的 DTS/PTS，用于检测时间戳回退与卡住（stalled）判定 */

    /* --- 伴生互斥锁创建 ------------------------------------------------------
     * SDL 的条件变量等待需要一个 mutex 参与；本线程等待 empty_queue_cond 时用的是
     * 这个私有锁而非 queue.mutex，以免与消费者的队列锁产生不必要的争用。
     * 创建失败说明内存不足，直接走 fail 分支统一回收资源。                                    */
    if (!wait_mutex) {
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateMutex(): %s\n", SDL_GetError());    /* 打印 SDL 错误串 */
        ret = AVERROR(ENOMEM);                                                    /* 置"内存不足"错误码 */
        goto fail;                                                                /* 跳转到统一清理出口 */
    }

    /* --- 初始状态复位 --------------------------------------------------------
     * st_index 全部填 -1：表示"尚未为任何媒体类型选定流"，后续 av_find_best_stream
     * 会把 -1 当作"由库自动挑最好的一条"的入参。eof 清零，避免上一轮播放残留状态。      */
    memset(st_index, -1, sizeof(st_index));                       /* 全部流下标初始化为 -1（未选定） */
    is->eof = 0;                                                  /* 清除文件结束标志 */

    /* --- 分配收包对象与解复用上下文 ------------------------------------------
     * pkt 用 av_packet_alloc 而不是栈对象，因为 packet 内部持有引用计数的 buffer，
     * 生命周期必须能跨越 av_read_frame / av_packet_unref 的多次循环。
     * ic 单独 avformat_alloc_context：这样我们能在打开前就挂上 interrupt_callback，
     * 否则打开网络输入时的阻塞将无法被 abort_request 打断。                                */
    pkt = av_packet_alloc();                                      /* 分配一个可复用的 AVPacket */
    if (!pkt) {
        av_log(NULL, AV_LOG_FATAL, "Could not allocate packet.\n");               /* 分配失败日志 */
        ret = AVERROR(ENOMEM);                                    /* 记录内存不足 */
        goto fail;                                                /* 统一清理出口 */
    }
    ic = avformat_alloc_context();                                /* 预分配 AVFormatContext，以便提前设置中断回调 */
    if (!ic) {
        av_log(NULL, AV_LOG_FATAL, "Could not allocate context.\n");              /* 分配失败日志 */
        ret = AVERROR(ENOMEM);                                    /* 记录内存不足 */
        goto fail;                                                /* 统一清理出口 */
    }
    /* --- 中断回调：让所有阻塞 IO 可被"退出"打断 --------------------------------
     * decode_interrupt_cb 内部只读 is->abort_request，因此 SDL_EventThread 或主线程
     * 一旦置位，本线程在 avformat_open_input / av_read_frame 内部轮询时即可立即返回失败。 */
    ic->interrupt_callback.callback = decode_interrupt_cb;        /* 注册中断判定函数 */
    ic->interrupt_callback.opaque = is;                           /* 把 VideoState 作为回调上下文传递 */

    /* --- MPEG-TS 的 scan_all_pmts --------------------------------------------
     * 默认 libavformat 只扫描"已知包含视频/音频"的 PMT，某些 TS 流会因此探测不到流。
     * ffplay 作为播放器希望尽量全探测，故在用户没有显式指定时临时置 1，并用
     * scan_all_pmts_set 记账，打开成功后从 format_opts 中删除，防止这些临时选项被
     * 后续 check_avoptions 误判为"用户写了未知选项"，也避免影响下一个输入。              */
    if (!av_dict_get(format_opts, "scan_all_pmts", NULL, AV_DICT_MATCH_CASE)) {
        av_dict_set(&format_opts, "scan_all_pmts", "1", AV_DICT_DONT_OVERWRITE);  /* 临时开启全 PMT 扫描 */
        scan_all_pmts_set = 1;                                    /* 记账：稍后需要回滚 */
    }
    /* --- 真正打开输入 --------------------------------------------------------
     * &ic 是"二级指针"：若 demuxer 内部需要替换上下文，会写回新指针，因此返回后必须
     * 使用出参的 ic。is->iformat 非空表示用户用 -f 强制指定了格式，否则自动探测。       */
    err = avformat_open_input(&ic, is->filename, is->iformat, &format_opts);  /* 打开容器并解析头部 */
    if (err < 0) {
        print_error(is->filename, err);                           /* 把 AVERROR 翻译成人类可读信息打印 */
        ret = -1;                                                 /* 本函数以失败返回 */
        goto fail;                                                /* 清理已分配资源 */
    }
    if (scan_all_pmts_set) /* 仅当本函数临时设置过该选项时才回滚 */
        av_dict_set(&format_opts, "scan_all_pmts", NULL, AV_DICT_MATCH_CASE);  /* 回滚临时选项（传 NULL 即删除键） */
    remove_avoptions(&format_opts, codec_opts);                   /* 把同时出现在 codec_opts 里的键从 format_opts 中剔除，避免同名选项冲突 */

    /* 剩下的 format_opts 若仍有未消费项，说明用户给了 demuxer 不认识的选项，直接报错退出。 */
    ret = check_avoptions(format_opts);                           /* 校验是否残留未使用的格式选项 */
    if (ret < 0) /* 存在未被 demuxer 消费的选项则直接失败 */
        goto fail;                                                /* 有未知选项 → 失败 */
    is->ic = ic;                                                  /* 上下文正式挂到 VideoState 上，其他线程从此可通过 is->ic 访问 */

    /* genpts：当容器本身不带时间戳时，让 libavformat 依据码率自行生成 PTS。
     * 对裸流/部分 MPEG 文件很有用，但有额外开销，故由命令行 -genpts 控制。              */
    if (genpts) /* 按 -genpts 开关启用 PTS 自动生成 */
        ic->flags |= AVFMT_FLAG_GENPTS;                           /* 打开生成 PTS 标志 */

    /* --- 探测每条流的编解码参数 ----------------------------------------------
     * avformat_find_stream_info 会真正读入并（试）解码若干帧，才能补全 codecpar 里的
     * 宽高、采样率、profile 等信息；这一步成功后，后面的"选流"才有依据。
     * 每条流可能需要独立的解码器选项，因此用 setup_find_stream_info_opts 把全局
     * codec_opts 复制成 ic->nb_streams 份指针数组；用完必须逐条 av_dict_free 再
     * av_freep(&opts)，否则数组本身与各项字典都会泄漏。
     * 注意 orig_nb_streams 在调用前抓取：find_stream_info 过程中 demuxer 可能新增流
     * （如 TS 里后出现的节目流），只释放"调用前就存在"的那批，避免越界。                */
    if (find_stream_info) {
        AVDictionary **opts;                                      /* 每条流一份解码器选项字典 */
        int orig_nb_streams = ic->nb_streams;                     /* 快照：调用前的流数量，用于精确释放 opts[] */

        err = setup_find_stream_info_opts(ic, codec_opts, &opts); /* 为每条流复制选项字典 */
        if (err < 0) {
            av_log(NULL, AV_LOG_ERROR, /* 选项准备失败的错误日志（跨行参数） */
                   "Error setting up avformat_find_stream_info() options\n");    /* 选项准备失败 */
            ret = err;                                            /* 透传错误码 */
            goto fail;                                            /* 清理出口 */
        }

        err = avformat_find_stream_info(ic, opts);                /* 试解码探测参数，成功后 st->codecpar 被补全 */

        for (i = 0; i < orig_nb_streams; i++) /* 只释放调用前已存在的流对应的字典 */
            av_dict_free(&opts[i]);                               /* 逐条释放选项字典 */
        av_freep(&opts);                                          /* 释放指针数组本身并把局部指针置空 */

        if (err < 0) {
            av_log(NULL, AV_LOG_WARNING, /* 参数探测失败的警告日志（跨行参数） */
                   "%s: could not find codec parameters\n", is->filename);        /* 探测失败仅告警（仍可能靠后续包补齐） */
            ret = -1;                                             /* 但 ffplay 选择放弃播放 */
            goto fail;                                            /* 清理出口 */
        }
    }

    /* --- 清除探测阶段造成的 EOF 标记 ------------------------------------------
     * 上一步 find_stream_info 可能已经把输入读到尾部，avio 的 eof_reached 一旦置位，
     * 主循环里的 avio_feof 判断会误认为播放结束。这里手动清零。
     * 这是上游公认的 hack：正确做法是 seek 回起点或判断队列/时钟而非 avio_feof。        */
    if (ic->pb) /* 有字节 IO 上下文时才需要清除 EOF 标记 */
        ic->pb->eof_reached = 0; // FIXME hack, ffplay maybe should not use avio_feof() to test for the end

    /* --- 决定"是否按字节 seek" ----------------------------------------------
     * 命令行未显式指定（seek_by_bytes < 0）时自动推断：要求格式支持按字节 seek
     * （非 AVFMT_NO_BYTE_SEEK）、格式存在时间戳不连续（AVFMT_TS_DISCONT，如多节目 TS、
     * 拼接文件，此时"时间戳 → 字节"映射不可靠，只能按字节定位），并且不是 ogg
     * （ogg 虽有 DISCONT 但页对齐机制使字节 seek 效果很差）。
     * 该全局标志影响后续 seek 分支：为真时用"文件位置百分比 → 字节偏移"，
     * 为假时用"时间戳 → av_seek_frame(AVSEEK_FLAG_BACKWARD)"。                          */
    if (seek_by_bytes < 0) /* 负值代表用户未指定，需自动推断 */
        seek_by_bytes = !(ic->iformat->flags & AVFMT_NO_BYTE_SEEK) && /* 条件一：格式支持按字节 seek */
                        !!(ic->iformat->flags & AVFMT_TS_DISCONT) && /* 条件二：格式存在时间戳不连续 */
                        strcmp("ogg", ic->iformat->name);          /* 三个条件同时满足才启用按字节 seek */

    /* 单帧最大允许时长：对时间戳不连续的格式收紧到 10 秒，防止一个错误时间戳把
     * 帧间隔算成几小时而导致画面长时间冻结；普通格式放宽到 3600 秒。供 video_refresh
     * / 时钟计算使用。                                                              */
    is->max_frame_duration = (ic->iformat->flags & AVFMT_TS_DISCONT) ? 10.0 : 3600.0;  /* 设置帧时长上限 */

    /* 用户没有用 -window_title 指定窗口标题时，尝试用容器里的 title 元数据拼出
     * "标题 - 文件名" 作为窗口/SDL 标题；av_asprintf 分配内存，进程退出前统一释放。    */
    if (!window_title && (t = av_dict_get(ic->metadata, "title", NULL, 0))) /* 无用户标题时用容器 title 生成窗口标题 */
        window_title = av_asprintf("%s - %s", t->value, input_filename);  /* 动态生成窗口标题字符串 */

    /* if seeking requested, we execute it */
    /* --- 处理命令行 -ss 指定的起始点（在做完探测之后才 seek）---------------------
     * 必须在 avformat_find_stream_info 之后 seek：否则没有索引/时间基准可用。
     * timestamp 计算：-ss 给的是"相对时间"（AV_TIME_BASE 单位），而容器里的时间轴
     * 可能有非零原点 ic->start_time（例如 MPEG-TS 常从 1.4 小时开始计数），因此绝对
     * 目标 = start_time + ic->start_time。
     * avformat_seek_file 的五个边界参数：(min_ts=-inf, ts=目标, max_ts=+inf) 表示
     * "任意一个不超过目标的最近关键帧都可以"，即向后对齐到关键帧，保证解码器能拿到
     * 完整参考链；stream_index=-1 表示以"容器全局时间轴"为单位。
     * 这里 seek 失败只告警不退出：从 0 开始播放仍是有价值的降级行为。                  */
    if (start_time != AV_NOPTS_VALUE) {
        int64_t timestamp;                                        /* 换算后的绝对 seek 目标 */

        timestamp = start_time;                                   /* 以用户给的相对时间为基准 */
        /* add the stream start time */
        if (ic->start_time != AV_NOPTS_VALUE) /* 容器有非零时间原点时才需要叠加 */
            timestamp += ic->start_time;                          /* 叠加容器时间轴原点，得到绝对时间戳 */
        ret = avformat_seek_file(ic, -1, INT64_MIN, timestamp, INT64_MAX, 0);  /* 执行全局向后 seek */
        if (ret < 0) {
            av_log(NULL, AV_LOG_WARNING, "%s: could not seek to position %0.3f\n", /* seek 失败警告（跨行参数） */
                    is->filename, (double)timestamp / AV_TIME_BASE);              /* 仅警告：退化为从头播放 */
        }
    }

    /* is_realtime 判断输入是否为"实时流"（如 DVB、网络采集、无时长容器）。
     * 该标志后续影响：infinite_buffer 默认值、播放进度条/时长显示、seek 能力判断，
     * 以及 EOF 后是否等待重试。                                                     */
    is->realtime = is_realtime(ic);                               /* 设置实时流标志 */

    /* -version/默认开启的状态输出：先用 ANSI 序列清掉当前行，再打印 av_dump_format
     * 的流列表，避免和进度刷新行串行错乱。                                          */
    if (show_status) {
        fprintf(stderr, "\x1b[2K\r");                             /* ESC[2K 清除整行 + 光标回到行首 */
        av_dump_format(ic, 0, is->filename, 0);                   /* 打印容器与各流的详细信息 */
    }

    /* --- 第一轮选流：解析 -ast/-vst/-sst 显式指定的 stream specifier ----------
     * 两条重要副作用：
     *  (1) st->discard = AVDISCARD_ALL：先把所有流标记为"全部丢弃"。只有真正被
     *      stream_component_open 打开的那条流会被改成 AVDISCARD_NONE。这样 demuxer
     *      （尤其 TS/MOV）可以跳过未被选中流的数据，省下大量 CPU 与带宽。
     *  (2) 清掉 AVSTREAM_EVENT_FLAG_METADATA_UPDATED：因为探测阶段必然会产生一次
     *      metadata，如果不清标志，主循环第一次 av_read_frame 后会误报"metadata 更新"，
     *      在窗口里刷出一行本属于初始信息的提示。容器级同理（见下一行）。
     * 每种媒体类型只取"第一个匹配"的 specifier（st_index[type] == -1 时才尝试匹配）。 */
    for (i = 0; i < ic->nb_streams; i++) {
        AVStream *st = ic->streams[i];                            /* 当前遍历到的流 */
        enum AVMediaType type = st->codecpar->codec_type;         /* 该流的媒体类型，未探明时为 -1 */
        st->discard = AVDISCARD_ALL;                              /* 默认丢弃，稍后只放开被选中的流 */
        if (type >= 0 && wanted_stream_spec[type] && st_index[type] == -1) /* 类型有效、用户指定了 specifier 且尚未匹配成功 */
            if (avformat_match_stream_specifier(ic, st, wanted_stream_spec[type]) > 0)  /* 按 a=1 / v:0 / s:eng 等语法匹配 */
                st_index[type] = i;                               /* 记录用户显式指定的流下标 */
        // Clear all pre-existing metadata update flags to avoid printing
        // initial metadata as update.
        st->event_flags &= ~AVSTREAM_EVENT_FLAG_METADATA_UPDATED; /* 清除流级"元数据已更新"标志 */
    }
    ic->event_flags &= ~AVFMT_EVENT_FLAG_METADATA_UPDATED;        /* 清除容器级"元数据已更新"标志 */

    /* specifier 写错（如 -vst 指向不存在的流）时：把 st_index 置 INT_MAX 而不是 -1。
     * 关键点在于 -1 会被 av_find_best_stream 解释成"请自动挑一条"，那就会静默违背用户
     * 意愿；置 INT_MAX 则既 >0 不触发自动选择，又因为超出范围而在后续 st_index[...] >= 0
     * 判断中不会去 streams[INT_MAX] 取数组元素导致越界。                              */
    for (i = 0; i < AVMEDIA_TYPE_NB; i++) {
        if (wanted_stream_spec[i] && st_index[i] == -1) {
            av_log(NULL, AV_LOG_ERROR, "Stream specifier %s does not match any %s stream\n", wanted_stream_spec[i], av_get_media_type_string(i));  /* 报告不匹配的 specifier */
            st_index[i] = INT_MAX;                                /* 哨兵值：既阻止自动选流也不参与数组访问 */
        }
    }

    /* --- 第二轮选流：自动挑选"最佳流" ----------------------------------------
     * av_find_best_stream(ic, type, wanted_stream, related_stream, ...) 语义：
     *   wanted_stream  >=0 → 尊重该指定（除非找不到）；
     *                  -1 → 自动挑（视频按分辨率/是否为封面图，音频按声道与码率等打分）；
     *                  INT_MAX → 强制"什么都不选"，返回负错误码。
     *   related_stream 用于同类型关联打分：选音频时以已选视频流为参考，可优先得到
     *   与该视频同节目/同语言组的音轨；选字幕时以音频（无音频则退回视频）为参考，
     *   从而挑到最可能被使用的那条字幕。
     * 顺序必须是 视频 → 音频 → 字幕，后两者依赖前者的结果作为 related_stream。
     * -novideo / -noaudio / -nosubtitle 直接把对应 st_index 覆盖为错误值，实现禁用。  */
    if (!video_disable) /* -novideo 时跳过视频选流 */
        st_index[AVMEDIA_TYPE_VIDEO] = /* 视频流下标的选择结果写回 */
            av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, /* 自动/按指定挑选最佳视频流（参数续行） */
                                st_index[AVMEDIA_TYPE_VIDEO], -1, NULL, 0);  /* 先选视频，无关联流 */
    if (!audio_disable) /* -noaudio 时跳过音频选流 */
        st_index[AVMEDIA_TYPE_AUDIO] = /* 音频流下标的选择结果写回 */
            av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, /* 挑选最佳音频流（参数续行） */
                                st_index[AVMEDIA_TYPE_AUDIO], /* 入参：用户指定的音频流下标或 -1/INT_MAX */
                                st_index[AVMEDIA_TYPE_VIDEO],     /* 以已选视频为关联参考 */
                                NULL, 0); /* 末参：flags=0 */
    if (!video_disable && !subtitle_disable) /* 字幕需视频与字幕均未禁用才选 */
        st_index[AVMEDIA_TYPE_SUBTITLE] = /* 字幕流下标的选择结果写回 */
            av_find_best_stream(ic, AVMEDIA_TYPE_SUBTITLE, /* 挑选最佳字幕流（参数续行） */
                                st_index[AVMEDIA_TYPE_SUBTITLE], /* 入参：用户指定的字幕流下标或 -1/INT_MAX */
                                (st_index[AVMEDIA_TYPE_AUDIO] >= 0 ?   /* 优先关联音频轨 */
                                 st_index[AVMEDIA_TYPE_AUDIO] : /* 无有效音频时退回用视频流作关联参考 */
                                 st_index[AVMEDIA_TYPE_VIDEO]),  /* 无音频时退回参考视频流 */
                                NULL, 0); /* 末参：flags=0 */

    /* --- 依据是否有视频决定窗口默认尺寸 --------------------------------------
     * show_mode 由全局变量快照到 VideoState（后续 -left/-right 按键会在两种模式间翻转）。
     * av_guess_sample_aspect_ratio 综合考虑容器级 SAR、流级 sample_aspect_ratio 与
     * 解码器 extradata 提示，得到非方形像素校正比；只有确实有视频尺寸时才设置窗口默认值。 */
    is->show_mode = show_mode;                                    /* 快照显示模式到播放器状态 */
    if (st_index[AVMEDIA_TYPE_VIDEO] >= 0) {
        AVStream *st = ic->streams[st_index[AVMEDIA_TYPE_VIDEO]]; /* 取选中的视频流 */
        AVCodecParameters *codecpar = st->codecpar;               /* 其编解码参数（宽高来自探测结果） */
        AVRational sar = av_guess_sample_aspect_ratio(ic, st, NULL);  /* 推断采样宽高比 */
        if (codecpar->width) /* 确认探测到了宽度才设置窗口尺寸 */
            set_default_window_size(codecpar->width, codecpar->height, sar);  /* 换算出 SDL 窗口默认大小 */
    }

    /* --- 按"音频 → 视频 → 字幕"顺序打开选中的流组件 ---------------------------
     * stream_component_open 内部会：解码器打开 → 更新 st->discard（放开该流）→
     * packet_queue_start/相关队列复位 → SDL_CreateThread 启动解码线程与渲染线程，
     * 并把 is->audio_stream / is->video_stream / is->subtitle_header 等写好。
     * 顺序原因：音频先开，可让音频时钟成为主时钟的候选；音频线程需要 seek 请求的
     * serial 基准，因此必须在主循环开始往队列塞包之前全部开完。
     * ret 先赋 -1：若视频被禁用/未选到，ret 保持负值，用于下一行决定 show_mode。       */
    /* open the streams */
    if (st_index[AVMEDIA_TYPE_AUDIO] >= 0) {
        stream_component_open(is, st_index[AVMEDIA_TYPE_AUDIO]);  /* 打开音频组件（含 audioq 与 audio 线程） */
    }

    ret = -1;                                                     /* 预置失败值：可能没有视频流 */
    if (st_index[AVMEDIA_TYPE_VIDEO] >= 0) {
        ret = stream_component_open(is, st_index[AVMEDIA_TYPE_VIDEO]);  /* 打开视频组件，返回值用于判断是否成功 */
    }
    /* 纯音频文件没有视频可渲染：若用户没指定显示模式，则成功打开视频用画面模式，
     * 否则用 RDFT（频谱）模式，让 ffplay 仍能在窗口里显示内容而不是空白。             */
    if (is->show_mode == SHOW_MODE_NONE) /* 未指定显示模式时才自动决定 */
        is->show_mode = ret >= 0 ? SHOW_MODE_VIDEO : SHOW_MODE_RDFT;  /* 按视频可用性回退显示模式 */

    /* 字幕最后打开：字幕解码依赖已确定的音视频时间轴（字幕的显示同步参考主时钟），
     * 且 subq 是一个"允许 overflow"的队列——见下方主循环 packet_queue_put 的说明。    */
    if (st_index[AVMEDIA_TYPE_SUBTITLE] >= 0) {
        stream_component_open(is, st_index[AVMEDIA_TYPE_SUBTITLE]);  /* 打开字幕组件（含 subq 与 subtitle 线程） */
    }

    /* 音视频皆无 → 没有任何可播放轨道（或滤镜图配置失败），继续跑主循环没有意义，
     * 必须硬失败退出，由 stream_close 回收已创建的线程与队列。                        */
    if (is->video_stream < 0 && is->audio_stream < 0) {
        av_log(NULL, AV_LOG_FATAL, "Failed to open file '%s' or configure filtergraph\n", /* 致命错误日志（跨行参数） */
               is->filename);                                     /* 打印致命错误 */
        ret = -1;                                                 /* 标记失败返回码 */
        goto fail;                                                /* 统一清理出口 */
    }

    /* 无限缓冲：实时流（直播/DVB）没有"文件末尾"可言，暂停时若限制队列大小会立刻
     * 反压导致丢流，故 realtime 时默认把包队列上限放开；-infbuf 可手工覆盖。          */
    if (infinite_buffer < 0 && is->realtime) /* infinite_buffer 为 -1 表示按输入性质自动决定 */
        infinite_buffer = 1;                                      /* 实时流默认启用无限缓冲 */

    /* ======================================================================
     * 主循环开始：本线程从此进入"读包 → 分发 → 处理控制事件"的永循环。
     * 循环体的典型顺序为：
     *   abort 检查 → 暂停/恢复（RTSP/MMSh 需要协议层暂停）→ 卡住等待（stalled）→
     *   continue_read_thread 反压等待 → （EOF 时）seek 回起点/退出/重试 →
     *   av_read_frame 取包 → 按 stream_index 投递到 audioq/videoq/subq →
     *   处理 is->seek_req（av_seek_frame + flush + serial++）。
     * 下面这段只做"暂停/恢复"的状态同步：只在 is->paused 发生跳变的那个循环周期执行，
     * 用 last_paused 做边沿检测，避免每轮都向协议层发 PAUSE/PLAY 请求。
     * av_read_pause / av_read_play 只对支持流式暂停的协议（RTSP、MMS 等）有意义：
     * 它让服务端停止推送数据，从而暂停时不会把网络缓冲撑爆；普通文件返回 ENOSYS，
     * 返回值被存进 is->read_pause_return，供后续（或日志）使用而不影响流程。
     * 注意：对本地文件，"暂停"实际是靠各渲染线程停止推进时钟实现的，本线程仍在读包。
     * ====================================================================== */
    for (;;) {
        if (is->abort_request)                                    /* 用户要求退出或出错：立即跳出主循环 */
            break;                                                /* 退出循环，进入收尾/返回 */
        if (is->paused != is->last_paused) {                      /* 检测暂停标志的跳变（边沿触发） */
            is->last_paused = is->paused;                         /* 更新上次状态，保证只处理一次 */
            if (is->paused) /* 暂停跳变：进入暂停则发 PAUSE */
                is->read_pause_return = av_read_pause(ic);        /* 通知流式协议暂停推送数据 */
            else /* 暂停跳变：恢复播放则发 PLAY */
                av_read_play(ic);                                 /* 通知流式协议恢复推送数据 */
        }
/* ==========================================================================
 * 【分段 13：源文件 ffplay.c 第 3080 行 ~ 第 3302 行】
 *
 * 本段位于 read_thread()（读取线程主函数，函数整体起始于上一分段）的最尾端，
 * 随后包含下一个顶层函数 stream_open()（第 3234 行）的完整实现。
 * 内容划分为四块：
 *   A. 主循环内的 RTSP / MMSH 条件编译保护块（3080~3089）
 *   B. 主循环尾部：seek 请求处理、附件封面入队、队列限流、播放结束（EOF）
 *      判定与循环播放、av_read_frame 读取与错误处理、metadata 更新打印、
 *      播放区间（-ss/-t）过滤与分包入队（3090~3215）
 *   C. read_thread 退出与清理：ret = 0、fail 标签、窗口关闭事件投递、
 *      销毁 wait_mutex（3217~3232）
 *   D. stream_open()：创建 VideoState、初始化帧队列/包队列/条件变量/三路
 *      时钟、音量与视频背景参数、SDL_CreateThread 启动 read_thread、
 *      失败路径统一走 fail 标签调用 stream_close（3234~3301）
 *
 * 线程协作总览：read_thread 是唯一的“生产者”线程，它把 AVPacket 投递到
 * is->videoq / is->audioq / is->subtitleq 三个包队列；解码线程（decode_thread，
 * 未在本段）与音频/视频/字幕时钟（audio/video/subtitle handler）作为消费者。
 * 三者通过 is->continue_read_thread 条件变量与全局 wait_mutex 进行背压协调：
 * 队列满或读取返回 EAGAIN 时，本线程在条件变量上超时等待 10ms 后重试；
 * 而 stream_close()/stream_seek() 等外部操作会广播该条件变量唤醒本线程，
 * 使其尽快检查 quit 标志与 seek_req 等请求位。
 * ========================================================================== */

/* --------------------------------------------------------------------------
 * 【A. RTSP / MMSH 流媒体专用保护块】（条件编译）
 *
 * CONFIG_RTSP_DEMUXER / CONFIG_MMSH_PROTOCOL 是 configure 阶段生成的
 * 0/1 宏（取自 config.h），表示本次构建是否编入了 RTSP 解复用器与
 * mmsh:（MMS HTTP 流媒体）协议支持。二者都没编入时，下面 9 行代码在
 * 预处理阶段被整体丢弃，不产生任何目标码。
 *
 * 语义：RTSP 与 MMSH 这类实时流协议必须在客户端持续读取数据（RTSP 的
 * RTP/RTCP 收包、MMSH 的心跳与 TCP 轮转）才能维持服务器侧的会话（session）
 * 与 hellos/keepalive。若用户暂停播放（is->paused）就让读取线程停止读取，
 * 服务器会因为收不到任何读取动作而判定客户端掉线并主动断开连接，恢复播放
 * 时只能重新握手。因此这里做了折中：暂停时不 break 出循环、也不去调用
 * av_read_frame 取新包（否则会不断累积无用的新数据），而是睡 10ms 后
 * 重新回到循环顶端，保持“线程活着、连接不被判定超时”的状态。
 * 判断条件：解复用器名字恰为 "rtsp"，或者存在 AVIOContext 且用户输入的
 * 文件名（全局 input_filename）以 "mmsh:" 开头。原代码注释自称 “XXX: horrible”，
 * 表明这是社区公认的权宜实现。
 * -------------------------------------------------------------------------- */
#if CONFIG_RTSP_DEMUXER || CONFIG_MMSH_PROTOCOL /* 仅当编入 RTSP 解复用器或 mmsh 协议时才编译本块 */
        if (is->paused && /* 处于暂停状态，且 */ /* 暂停 + 实时流协议时需要保持读取线程存活 */
                (!strcmp(ic->iformat->name, "rtsp") || /* 条件一：当前解复用器为 rtsp */
                 (ic->pb && !strncmp(input_filename, "mmsh:", 5)))) { /* 条件二：有 IO 上下文且输入 URL 前缀为 mmsh: */
            /* wait 10 ms to avoid trying to get another packet */
            /* XXX: horrible */
            SDL_Delay(10); /* 让出 CPU 10 毫秒，既维持连接又避免疯狂取包 */
            continue; /* 回到 for(;;) 循环开头，重新检查 quit/seek 等标志 */
        }
#endif /* 条件编译块结束 */

/* --------------------------------------------------------------------------
 * 【B1. 用户/外部发起的 seek（跳转）请求处理】
 *
 * seek_req 由 stream_seek()（其他线程或事件循环）置 1，同时写入
 * seek_pos（目标时间戳，AV_TIME_BASE 单位）、seek_rel（相对偏移量）、
 * seek_flags（AVSEEK_FLAG_* 位）与 seek_minc/seek_maxc 等字段。
 * 本块是“请求-应答”模型中的应答侧：读取线程在自己的上下文里真正调用
 * avformat_seek_file，因为只有它知道当前 ic 的状态，且在读取线程内 seek
 * 能与后续的 av_read_frame 天然串行，避免并发访问解复用器。
 *
 * seek_min / seek_max 的构造：
 *   正向跳转（seek_rel > 0）时给出下界 seek_target - seek_rel + 2，上界无限；
 *   反向跳转（seek_rel < 0）时给出上界 seek_target - seek_rel - 2，下界无限；
 *   否则退化为 min=max=seek_target（精确 seek）。
 * 那个 ±2 是补偿生成 seek_pos/seek_rel 时的舍入方向问题（见源码 FIXME）。
 * 传给 avformat_seek_file 的 stream_index = -1 表示按容器全局时间轴 seek。
 *
 * seek 成功后必须做的三件事：
 *   1) 清空三个包队列（packet_queue_flush），丢弃旧时间轴的残留包；
 *      flush 会递增队列的 serial“代次”号，下游解码线程据此丢弃已在途的旧帧；
 *   2) 重设外部时钟 extclk：按字节 seek（AVSEEK_FLAG_BYTE）时时间未知，
 *      设为 NAN；否则设为 seek_target 换算成秒，使 -exter_sync 模式立刻跟上；
 *   3) 清 seek_req、重新置 queue_attachments_req（封面附件需重新入队）、
 *      清 eof 标志；若当前处于暂停，调用 step_to_next_frame 让画面刷到新位置。
 * -------------------------------------------------------------------------- */
        if (is->seek_req) { /* 存在待处理的跳转请求 */
            int64_t seek_target = is->seek_pos; /* 跳转目标时间戳（AV_TIME_BASE 单位） */
            int64_t seek_min    = is->seek_rel > 0 ? seek_target - is->seek_rel + 2: INT64_MIN; /* 正向跳转时的下界，否则不限下界 */
            int64_t seek_max    = is->seek_rel < 0 ? seek_target - is->seek_rel - 2: INT64_MAX; /* 反向跳转时的上界，否则不限上界 */
/* 下面两行是源文件自带的 C++ 双斜杠风格 FIXME 注释，为保持“逐字复制每一行”
 * 而原样保留，其文字与缩进均未改动；含义：这里的加减 2 修正，源自生成
 * seek_pos / seek_rel 两个变量时的舍入方向不正确。 */
// FIXME the +-2 is due to rounding being not done in the correct direction in generation
//      of the seek_pos/seek_rel variables

            ret = avformat_seek_file(is->ic, -1, seek_min, seek_target, seek_max, is->seek_flags); /* 在容器层执行真正的 seek，-1 表示全局流 */
            if (ret < 0) { /* seek 失败 */
                av_log(NULL, AV_LOG_ERROR, /* 打印错误日志，继续用旧位置播放 */
                       "%s: error while seeking\n", is->ic->url); /* 输出出错的媒体 URL */
            } else { /* seek 成功，进入队列清理与时钟重置 */
                if (is->audio_stream >= 0) /* 存在音频流时 */
                    packet_queue_flush(&is->audioq); /* 清空音频包队列并递增其 serial */
                if (is->subtitle_stream >= 0) /* 存在字幕流时 */
                    packet_queue_flush(&is->subtitleq); /* 清空字幕包队列并递增其 serial */
                if (is->video_stream >= 0) /* 存在视频流时 */
                    packet_queue_flush(&is->videoq); /* 清空视频包队列并递增其 serial */
                if (is->seek_flags & AVSEEK_FLAG_BYTE) { /* 按字节偏移方式跳转，时间基准未知 */
                   set_clock(&is->extclk, NAN, 0); /* 外部时钟置为 NAN（无有效时间），不更新串口 */
                } else { /* 按时间方式跳转 */
                   set_clock(&is->extclk, seek_target / (double)AV_TIME_BASE, 0); /* 外部时钟设为目标秒数 */
                }
            }
            is->seek_req = 0; /* 复位请求标志，避免下一轮重复 seek */
            is->queue_attachments_req = 1; /* 请求重新把封面附件（若有）投入视频队列 */
            is->eof = 0; /* seek 后不再处于文件末尾状态 */
            if (is->paused) /* 若当前是暂停中 */
                step_to_next_frame(is); /* 主动推进一帧，让暂停画面刷新到跳转后的位置 */
        }

/* --------------------------------------------------------------------------
 * 【B2. 内嵌封面附件（attached picture）入队】
 *
 * 许多音频文件（MP3 的 ID3 APIC、FLAC 的 PICTURE 块等）会把专辑封面以
 * “附件”形式存放在某个视频流里，该流的 disposition 带 AV_DISPOSITION_ATTACHED_PIC，
 * 解码器不会产出真实视频帧，封面数据直接挂在 st->attached_pic（一个 AVPacket）上。
 * stream_component_open 在打开这类流时会置 queue_attachments_req = 1，
 * 由读取线程在这里把附件包复制一份（av_packet_ref 引用计数式引用）投进视频
 * 队列，随后再投入一个“空包”（null packet）作为流结束哨兵，
 * 使解码线程能够收尾并让帧队列产生一帧可显示的封面图像。
 * 处理完立即清零请求位，保证只入队一次（否则每轮循环都会重复塞封面）。
 * -------------------------------------------------------------------------- */
        if (is->queue_attachments_req) { /* 需要入队封面附件 */
            if (is->video_st && is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC) { /* 当前视频流确实是“附件图片”流 */
                if ((ret = av_packet_ref(pkt, &is->video_st->attached_pic)) < 0) /* 引用封面附件数据到 pkt，失败则退出线程 */
                    goto fail; /* 引用失败（内存不足），统一走退出清理 */
                packet_queue_put(&is->videoq, pkt); /* 把封面包投入视频包队列 */
                packet_queue_put_nullpacket(&is->videoq, pkt, is->video_stream); /* 追投空包作为该流结束哨兵 */
            }
            is->queue_attachments_req = 0; /* 清零请求位，避免重复入队 */
        }

/* --------------------------------------------------------------------------
 * 【B3. 读取消极（背压）：队列已足够满就不再读】
 *
 * MAX_QUEUE_SIZE 为 15000000 字节，用于限制三个包队列占用内存总量，避免
 * 快网络下把整部电影读进内存。stream_has_enough_packets 对每一路判断：
 * 该路不存在（st==NULL 或 index<0）视为“已满足”；否则要求队列内已缓存
 * nb 个包（音频/字幕 25 个、视频 3 个）且首包时间距队首不少于 0.5 秒。
 * 三路都“够了”或总字节超限即触发限流。
 *
 * infinite_buffer 是 -infinite_buffer 选项（全局）：置 1 时完全关闭本判断，
 * 允许无限缓冲。注意这里用 SDL_CondWaitTimeout 而非 SDL_Delay：
 * 等待期间持有 wait_mutex 并挂在 continue_read_thread 上，
 * 于是 stream_close()/stream_seek() 一旦广播条件变量，本线程可立刻醒来，
 * 使“退出”与“跳转”在队列满的情况下依然能够被及时响应（10ms 是兜底超时）。
 * -------------------------------------------------------------------------- */
        /* if the queue are full, no need to read more */
        if (infinite_buffer<1 && /* 未开启无限缓冲，且 */ /* 无限缓冲关闭时才做背压判断 */
              (is->audioq.size + is->videoq.size + is->subtitleq.size > MAX_QUEUE_SIZE /* 三队列缓存总字节数超过上限 */
            || (stream_has_enough_packets(is->audio_st, is->audio_stream, &is->audioq) && /* 音频侧缓存已足够 */
                stream_has_enough_packets(is->video_st, is->video_stream, &is->videoq) && /* 视频侧缓存已足够 */
                stream_has_enough_packets(is->subtitle_st, is->subtitle_stream, &is->subtitleq)))) { /* 且字幕侧缓存也已足够 */
            /* wait 10 ms */
            SDL_LockMutex(wait_mutex); /* 加锁，准备在条件变量上等待 */
            SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, 10); /* 最多睡 10ms，期间可被 seek/close 唤醒 */
            SDL_UnlockMutex(wait_mutex); /* 解锁 */
            continue; /* 回到循环开头重新判断各种请求位 */
        }

/* --------------------------------------------------------------------------
 * 【B4. 播放结束判定与循环播放 / 自动退出】
 *
 * 判定“真的放到头了”的三个条件必须同时成立（未暂停）：
 *   - 没有音频流，或音频解码线程已宣告结束（auddec.finished 与本队列
 *     当前 serial 相等，即“这一代”包已全部消费完）且采样帧队列 sampq 无剩余帧；
 *   - 视频侧同理（viddec.finished 与 videoq.serial 相等且 pictq 无剩余帧）。
 * 用 serial 比较而非布尔量，是为了避免 seek 之后旧的 finished 造成误判。
 *
 * 收尾动作：
 *   loop != 1 且（loop 为 0 表示无限循环，或 loop 自减后仍非 0 表示有限次循环）
 *     -> 调用 stream_seek 回到 start_time（未指定则 0），实现 -loop 参数；
 *   否则若 autoexit（-autoexit）为真 -> 置 ret = AVERROR_EOF 并跳到 fail 标签，
 *     让线程正常返回并向主线程投递退出事件，从而结束整个 ffplay 进程。
 * 该块只判定一次并触发跳转，随后 seek_req 会在下一轮循环被处理。
 * -------------------------------------------------------------------------- */
        if (!is->paused && /* 非暂停状态，且 */ /* 仅在正常播放（未暂停）时才判断是否放完 */
            (!is->audio_st || (is->auddec.finished == is->audioq.serial && frame_queue_nb_remaining(&is->sampq) == 0)) && /* 音频不存在，或音频解码结束且无剩余音频帧 */
            (!is->video_st || (is->viddec.finished == is->videoq.serial && frame_queue_nb_remaining(&is->pictq) == 0))) { /* 视频不存在，或视频解码结束且无剩余视频帧 */
            if (loop != 1 && (!loop || --loop)) { /* 非“单次播放”，且无限循环或剩余循环次数仍大于 0 */
                stream_seek(is, start_time != AV_NOPTS_VALUE ? start_time : 0, 0, 0); /* 从头（或 -ss 起点）重新播放 */
            } else if (autoexit) { /* 循环已耗尽且指定了 -autoexit */
                ret = AVERROR_EOF; /* 以 EOF 作为线程退出码 */
                goto fail; /* 跳到统一清理出口 */
            }
        }

/* --------------------------------------------------------------------------
 * 【B5. 读取一帧（一个 AVPacket）并处理读取错误 / EOF】
 *
 * av_read_frame 从容器读出下一 packet（复用到共享的 pkt，注意 pkt 是
 * 线程开头 av_packet_alloc 出来的、每次循环由下游或 unref 归零的单一缓冲）。
 * 返回值 < 0 的分支：
 *   1) 遇到真正的结束（AVERROR_EOF 或 avio 层已到文件尾）且尚未标记过 eof：
 *      给每一路存在的流投一个“空包”哨兵，通知解码线程“本代数据读完了”，
 *      解码线程会把已解码帧刷完并置 dec->finished = q->serial；随后置 is->eof = 1，
 *      保证哨兵只投一次，不会在后续循环里反复投递。
 *   2) 若 IO 上下文本身记录了硬错误（ic->pb->error，例如网络断开）：
 *      autoexit 模式跳 fail 走完整退出流程；否则 break 跳出读取循环，
 *      让已经解码到队列里的数据继续播放（“断流后播完缓冲”的行为）。
 *   3) 其余情况多为 EAGAIN（非阻塞/网络未及时到达）：同样在条件变量上等
 *      10ms 后 continue 重试，不视为致命错误。
 * 读取成功则把 is->eof 复位，以便 seek 或续播之后能再次产生一轮哨兵。
 * -------------------------------------------------------------------------- */
        ret = av_read_frame(ic, pkt); /* 读取下一个数据包到 pkt */
        if (ret < 0) { /* 读取失败或到达末尾 */
            if ((ret == AVERROR_EOF || avio_feof(ic->pb)) && !is->eof) { /* 确实读到末尾，且本代尚未投递过哨兵 */
                if (is->video_stream >= 0) /* 视频流存在 */
                    packet_queue_put_nullpacket(&is->videoq, pkt, is->video_stream); /* 向视频队列投空包哨兵，触发解码收尾 */
                if (is->audio_stream >= 0) /* 音频流存在 */
                    packet_queue_put_nullpacket(&is->audioq, pkt, is->audio_stream); /* 向音频队列投空包哨兵 */
                if (is->subtitle_stream >= 0) /* 字幕流存在 */
                    packet_queue_put_nullpacket(&is->subtitleq, pkt, is->subtitle_stream); /* 向字幕队列投空包哨兵 */
                is->eof = 1; /* 标记已投递哨兵，避免重复投递 */
            }
            if (ic->pb && ic->pb->error) { /* IO 层记录了不可恢复的错误 */
                if (autoexit) /* 要求自动退出 */
                    goto fail; /* 走完整清理并通知主线程退出 */
                else /* 否则仅结束读取循环 */
                    break; /* 跳出 for(;;)，保留已有缓冲继续播放 */
            }
            SDL_LockMutex(wait_mutex); /* 加锁 */
            SDL_CondWaitTimeout(is->continue_read_thread, wait_mutex, 10); /* 短暂等待后重试，等待期间可被唤醒 */
            SDL_UnlockMutex(wait_mutex); /* 解锁 */
            continue; /* 重试读取 */
        } else { /* 读取成功 */
            is->eof = 0; /* 复位 EOF 标记 */
        }

/* --------------------------------------------------------------------------
 * 【B6. 运行期 metadata（元数据）变化打印】
 *
 * 仅在 -show_status（show_status 全局变量）开启时执行，典型场景是 Icecast /
 * SHOUTcast 等网络电台在直播过程中动态更换当前曲目信息。
 * 容器级 event_flags 带 AVFMT_EVENT_FLAG_METADATA_UPDATED 表示全局 metadata
 * 变了；流级 event_flags 带 AVSTREAM_EVENT_FLAG_METADATA_UPDATED 表示对应流
 * 的 metadata 变了。打印前先用 ANSI 转义序列 "\x1b[2K\r" 清掉同一行的状态
 * 输出，避免与新信息串行混排；dump_dictionary 来自 cmdline 生成的模块，
 * 负责把 AVDictionary 逐条缩进打印。流级信息前会先 snprintf 出带流号的标题。
 * 打印完成后（B7）必须手工清除这两个 event 标志位，否则会重复刷屏。
 * -------------------------------------------------------------------------- */
        if (show_status) { /* 仅在开启状态显示时才打印元数据 */
            if (ic->event_flags & AVFMT_EVENT_FLAG_METADATA_UPDATED) { /* 容器级元数据已更新 */
                fprintf(stderr, "\x1b[2K\r"); /* 用 ANSI 序列清除当前行并回到行首 */
                dump_dictionary(NULL, ic->metadata, /* 打印全局元数据字典 */
                                "\r  New metadata", "    ", AV_LOG_INFO); /* 标题与缩进前缀 */
            }
            if (ic->streams[pkt->stream_index]->event_flags & /* 本包所属流的元数据已更新 */
                AVSTREAM_EVENT_FLAG_METADATA_UPDATED) { /* 流级元数据更新标志位 */
                fprintf(stderr, "\x1b[2K\r"); /* 清除当前行输出 */
                snprintf(metadata_description, /* 组装带流号的打印标题 */
                         sizeof(metadata_description), /* 缓冲区长度，防溢出 */
                         "\r  New metadata for stream %d", /* 标题模板 */
                         pkt->stream_index); /* 流下标 */
                dump_dictionary(NULL, ic->streams[pkt->stream_index]->metadata, /* 打印该流的元数据 */
                                   metadata_description, "    ", AV_LOG_INFO); /* 使用刚组装的标题 */
            }
        }
/* --------------------------------------------------------------------------
 * 【B7. 清除元数据事件标志位】
 * 这两个标志是“一次性通知”，打印后必须清零，容器级与流级分别清除；
 * 流级只清本包所属流，其它流的更新留给各自的数据包处理。
 * -------------------------------------------------------------------------- */
        ic->event_flags &= ~AVFMT_EVENT_FLAG_METADATA_UPDATED; /* 复位容器级元数据事件标志 */
        ic->streams[pkt->stream_index]->event_flags &= ~AVSTREAM_EVENT_FLAG_METADATA_UPDATED; /* 复位本包所属流的元数据事件标志 */

/* --------------------------------------------------------------------------
 * 【B8. 按用户指定的播放区间过滤数据包（-ss / -t 语义落地）】
 *
 * 若包的时间戳落在用户指定的播放区间内就投入对应包队列，否则直接 unref 丢弃，
 * 这样即便 -ss 的起点很深，也不会把区间外的数据交给解码线程，
 * 是对 -t/-duration 限制最经济的实现方式。
 * 计算过程：
 *   stream_start_time：本流自己的起始时间（可能为 AV_NOPTS_VALUE）；
 *   pkt_ts：优先用 pts，pts 无效时退化为 dts；
 *   pkt_in_play_range：duration 为 AV_NOPTS_VALUE（未指定 -t）时恒为真；
 *     否则把包时间戳减去流起始时间、再乘本流 time_base 换算成秒，
 *     减去全局 start_time（AV_TIME_BASE 单位换算成秒）得到“相对起点的秒数”，
 *     与 duration/1000000 秒比较，小于等于即视为在区间内。
 * 分派规则：音频包入 audioq；视频包入 videoq（但显式排除 AV_DISPOSITION_ATTACHED_PIC
 * 的封面流，封面只由 B2 附件逻辑负责投递，避免重复显示）；字幕包入 subtitleq；
 * 其余（未知流、区间外的包）统一 av_packet_unref 释放引用，防止内存泄漏。
 * 入队成功后 pkt 的所有权转移给队列，因此循环开头不需要再 unref。
 * -------------------------------------------------------------------------- */
        /* check if packet is in play range specified by user, then queue, otherwise discard */
        stream_start_time = ic->streams[pkt->stream_index]->start_time; /* 取本包所属流的起始时间戳 */
        pkt_ts = pkt->pts == AV_NOPTS_VALUE ? pkt->dts : pkt->pts; /* 取包时间戳，pts 无效则用 dts */
        pkt_in_play_range = duration == AV_NOPTS_VALUE || /* 未指定播放时长时恒为区间内，否则 */ /* 计算包是否落在 -t 指定的时长范围内 */
                (pkt_ts - (stream_start_time != AV_NOPTS_VALUE ? stream_start_time : 0)) * /* 相对本流起点的时钟数 */
                av_q2d(ic->streams[pkt->stream_index]->time_base) - /* 换算为秒 */
                (double)(start_time != AV_NOPTS_VALUE ? start_time : 0) / 1000000 /* 再减去 -ss 起点秒数 */
                <= ((double)duration / 1000000); /* 与 -t 时长（秒）比较 */
        if (pkt->stream_index == is->audio_stream && pkt_in_play_range) { /* 属于当前音频流且在区间内 */
            packet_queue_put(&is->audioq, pkt); /* 投入音频队列，所有权移交队列 */
        } else if (pkt->stream_index == is->video_stream && pkt_in_play_range /* 属于当前视频流且在区间内，*/
                   && !(is->video_st->disposition & AV_DISPOSITION_ATTACHED_PIC)) { /* 且不是封面附件流 */
            packet_queue_put(&is->videoq, pkt); /* 投入视频队列 */
        } else if (pkt->stream_index == is->subtitle_stream && pkt_in_play_range) { /* 属于当前字幕流且在区间内 */
            packet_queue_put(&is->subtitleq, pkt); /* 投入字幕队列 */
        } else { /* 其它流、区间外的包 */
            av_packet_unref(pkt); /* 释放本包引用，防止内存泄漏 */
        }
    } /* for (;;) 主循环结束：正常路径只能由 break（IO 错误）到达此处 */

/* --------------------------------------------------------------------------
 * 【C. read_thread 退出与资源清理（含 fail 标签）】
 *
 * ret = 0：走到这里说明是“正常结束读取循环”，把返回值清零，
 * 使下面的 if (ret != 0) 不会向主线程投递退出事件。
 *
 * fail 标签：本函数内所有 goto fail（打开失败、内存不足、autoexit 退出、
 * seek 期间附件引用失败等）都汇聚到这里统一善后。
 *   - if (ic && !is->ic) avformat_close_input(&ic)：只有在 stream_open 之后
 *     尚未把 ic 交回 VideoState（或 stream_close 已经接管）时才由本线程关闭，
 *     避免与 stream_close 重复释放同一 AVFormatContext；
 *   - av_packet_free(&pkt)：释放线程私有的共享 AVPacket；
 *   - ret != 0 时构造 FF_QUIT_EVENT 事件，data1 携带 VideoState 指针，
 *     SDL_PushEvent 投递给主线程事件循环，主线程据此调用 stream_close 并退出，
 *     这是“读取线程出错 -> 整个播放器退出”的唯一跨线程通知通道；
 *   - SDL_DestroyMutex(wait_mutex)：销毁本线程独占使用的互斥锁。
 *     注意 wait_mutex 是 read_thread 内部创建的 static 全局，故由本线程销毁；
 *     与之配对的 continue_read_thread 条件变量则由 stream_close 负责销毁。
 * 函数固定 return 0：SDL 线程返回值不用于错误传递，错误通过事件告知主线程。
 * -------------------------------------------------------------------------- */
    ret = 0; /* 正常结束读取循环，返回码归零 */
 fail: /* 统一退出清理标签 */
    if (ic && !is->ic) /* 本线程持有 ic 但 VideoState 未接管时 */
        avformat_close_input(&ic); /* 关闭并释放容器上下文，避免与 stream_close 重复释放 */

    av_packet_free(&pkt); /* 释放线程私有的共享 AVPacket */
    if (ret != 0) { /* 异常退出时通知主线程 */
        SDL_Event event; /* 待投递的 SDL 事件 */

        event.type = FF_QUIT_EVENT; /* 事件类型：要求退出 */
        event.user.data1 = is; /* 附带 VideoState 指针，供主线程定位会话 */
        SDL_PushEvent(&event); /* 推入 SDL 事件队列，交主线程事件循环处理 */
    }
    SDL_DestroyMutex(wait_mutex); /* 销毁本线程创建并独占使用的互斥锁 */
    return 0; /* SDL 线程入口固定返回 0，错误信息已通过事件传递 */
}

/* ==========================================================================
 * 【D. stream_open() —— 建立一路播放会话并启动读取线程】
 *
 * 原型：static VideoState *stream_open(const char *filename, const AVInputFormat *iformat)
 * 参数：
 *   filename —— 用户输入的媒体文件路径或 URL（原样保存，不做拷贝语义之外的解析）；
 *   iformat  —— 由命令行 -f 指定的强制解复用器，可为 NULL（表示自动探测）。
 * 返回值：成功返回新建并已开始工作的 VideoState*；任何一步失败返回 NULL
 *        （内部通过 fail 标签统一走 stream_close 回收半成品对象）。
 *
 * 职责与线程关系：
 *   1) 分配并初始化 VideoState —— 整个播放器的“会话根对象”，此后所有
 *      线程（读取/解码/音频/视频/字幕/SDL 事件）都以它作为共享上下文；
 *   2) 建立四个帧队列 + 三个包队列的“两级流水线”：
 *      包队列（videoq/audioq/subtitleq）由 read_thread 填充、解码线程消费；
 *      帧队列（pictq/sampq/subpq）由解码线程填充、渲染/显示线程消费；
 *      frame_queue_init 的 last 参数（1 或 0）决定该帧队列是否保留最后一帧
 *      （视频与音频为 1，暂停或 EOF 时画面/声音可复现；字幕为 0）；
 *   3) 创建 continue_read_thread 条件变量 —— 与全局 wait_mutex 配合实现
 *      背压与快速唤醒（见 B3/B5）；
 *   4) 初始化三路时钟 vidclk/audclk/extclk，并把时钟与对应包队列的 serial
 *      绑定（got_serial），使 clock 与 seek 代次联动；extclk 特殊地绑定自身 serial；
 *   5) 处理 -volume 与 -video_background 两个选项，写入会话级渲染参数；
 *   6) SDL_CreateThread 启动 read_thread，参数即为 is。此后本函数立即返回，
 *      不等待线程结束 —— 生命周期由主线程的 stream_close 统一收尾。
 *
 * 关于窗口标题与 SDL 事件：本函数不直接设置窗口标题。stream_open 返回后，
 * 调用方 main 中的循环会以返回值 is 作为全局当前会话，随后 show_window /
 * SDL_CreateWindow 与 SDL 事件循环（display 线程、事件里的 SDL_QUIT 与
 * FF_QUIT_EVENT 等）围绕这个 is 工作；read_thread 内部出错时正是通过
 * FF_QUIT_EVENT（见上面 C 段）反馈给该事件循环。此处也尚未创建任何窗口，
 * 因此不存在“此处创建窗口”的语义。
 * ========================================================================== */
static VideoState *stream_open(const char *filename, /* 形参：媒体文件路径或 URL */
                               const AVInputFormat *iformat) /* 形参：强制指定的解复用器，可为 NULL */
{
    VideoState *is; /* 新建的会话根对象指针 */

    is = av_mallocz(sizeof(VideoState)); /* 零初始化分配 VideoState，避免残留字段 */
    if (!is) /* 分配失败 */
        return NULL; /* 直接返回，此时对象未建立，无需 stream_close */
    is->last_video_stream = is->video_stream = -1; /* 当前与上一次的视频流下标都置“无” */
    is->last_audio_stream = is->audio_stream = -1; /* 当前与上一次的音频流下标都置“无” */
    is->last_subtitle_stream = is->subtitle_stream = -1; /* 当前与上一次的字幕流下标都置“无” */
    is->filename = av_strdup(filename); /* 复制一份文件名字符串，生命周期随会话 */
    if (!is->filename) /* 复制失败（内存不足） */
        goto fail; /* 统一清理路径 */
    is->iformat = iformat; /* 保存强制解复用器指定 */
    is->ytop    = 0; /* 视频窗口左上角纵坐标初值 */
    is->xleft   = 0; /* 视频窗口左上角横坐标初值 */

    /* start video display */
    /* 帧队列容量：视频 VIDEO_PICTURE_QUEUE_SIZE、音频 SAMPLE_QUEUE_SIZE、
     * 字幕 SUBPICTURE_QUEUE_SIZE；最后一个实参 1/0 表示是否保留最后一帧。
     * 注意帧队列内部会引用对应的包队列，因此必须在包队列初始化之前先建好，
     * 三者任一失败都跳到 fail。 */
    if (frame_queue_init(&is->pictq, &is->videoq, VIDEO_PICTURE_QUEUE_SIZE, 1) < 0) /* 初始化视频帧队列，保留最后一帧 */
        goto fail; /* 失败则统一清理 */
    if (frame_queue_init(&is->subpq, &is->subtitleq, SUBPICTURE_QUEUE_SIZE, 0) < 0) /* 初始化字幕帧队列，不保留最后一帧 */
        goto fail; /* 失败则统一清理 */
    if (frame_queue_init(&is->sampq, &is->audioq, SAMPLE_QUEUE_SIZE, 1) < 0) /* 初始化音频采样帧队列，保留最后一帧 */
        goto fail; /* 失败则统一清理 */

    /* 三个包队列初始化，内部会创建各自的互斥锁与条件变量；
     * 用 || 短路串联，任一失败即整体失败。 */
    if (packet_queue_init(&is->videoq) < 0 || /* 初始化视频包队列 */
        packet_queue_init(&is->audioq) < 0 || /* 初始化音频包队列 */
        packet_queue_init(&is->subtitleq) < 0) /* 初始化字幕包队列 */
        goto fail; /* 任一失败统一清理 */

    /* 创建用于唤醒读取线程的条件变量；它与全局 wait_mutex 配对使用，
     * 是 seek / 队列满 / 关闭 三类场景下唤醒 read_thread 的唯一手段。 */
    if (!(is->continue_read_thread = SDL_CreateCond())) { /* 创建条件变量失败 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateCond(): %s\n", SDL_GetError()); /* 记录 SDL 错误说明 */
        goto fail; /* 统一清理 */
    }

    /* 初始化三个同步时钟，并把每个时钟与对应包队列的 serial（代次号）绑定：
     * 这样 seek 递增 serial 时，get_clock 会立刻发现“时间戳属于旧代次”而拒绝使用。
     * extclk（外部时钟，用于 -exter_sync 同步到外部系统时间）绑定自身 serial。 */
    init_clock(&is->vidclk, &is->videoq.serial); /* 视频时钟绑定视频队列代次 */
    init_clock(&is->audclk, &is->audioq.serial); /* 音频主时钟绑定音频队列代次 */
    init_clock(&is->extclk, &is->extclk.serial); /* 外部时钟绑定自身代次 */
    is->audio_clock_serial = -1; /* 音频时钟快照的代次初值，-1 表示尚无有效值 */
    /* -volume 取值合法性检查：只在越界时给出告警，真正的裁剪在下方 av_clip */
    if (startup_volume < 0) /* 初始音量小于 0 */
        av_log(NULL, AV_LOG_WARNING, "-volume=%d < 0, setting to 0\n", startup_volume); /* 提示将被钳到 0 */
    if (startup_volume > 100) /* 初始音量大于 100 */
        av_log(NULL, AV_LOG_WARNING, "-volume=%d > 100, setting to 100\n", startup_volume); /* 提示将被钳到 100 */
    /* -video_background 解析：控制视频画面之外的背景绘制方式，
     * 结果写入会话级渲染参数 render_params，供显示线程使用。
     *   "none" -> 不绘制背景；
     *   "tiles"（默认，strcmp 非 0 时进入本分支前已排除 "none"）-> 保持默认的棋盘格背景；
     *   其它字符串 -> 按颜色字符串解析，成功则使用纯色背景，失败视为参数错误并退出。 */
    if (video_background) { /* 用户显式指定了背景参数 */
        if (!strcmp(video_background, "none")) { /* 指定为无背景 */
            is->render_params.video_background_type = VIDEO_BACKGROUND_NONE; /* 记录：不绘制背景 */
        } else if (strcmp(video_background, "tiles")) { /* 既非 none 也非 tiles，视为颜色串 */
            if (av_parse_color(is->render_params.video_background_color, video_background, -1, NULL) >= 0) /* 解析颜色字符串到 RGBA 数组 */
                is->render_params.video_background_type = VIDEO_BACKGROUND_COLOR; /* 解析成功：使用纯色背景 */
            else /* 解析失败 */
                goto fail; /* 参数非法，走清理路径返回 NULL */
        }
    }
    /* 音量两级裁剪：先钳到用户口径 0~100，再线性映射到 SDL 的 0~SDL_MIX_MAXVOLUME */
    startup_volume = av_clip(startup_volume, 0, 100); /* 裁剪到百分比区间 */
    startup_volume = av_clip(SDL_MIX_MAXVOLUME * startup_volume / 100, 0, SDL_MIX_MAXVOLUME); /* 映射为 SDL 混音音量域 */
    is->audio_volume = startup_volume; /* 会话初始音量 */
    is->muted = 0; /* 初始不静音 */
    is->av_sync_type = av_sync_type; /* 采用全局 -sync 指定的同步基准（音频/视频/外部） */
    /* 启动读取线程：入口 read_thread，线程名 "read_thread"，参数为会话对象 is。
     * 至此本函数职责完成，立即返回而不等待线程结束。 */
    is->read_tid     = SDL_CreateThread(read_thread, "read_thread", is); /* 创建并启动读取线程 */
    if (!is->read_tid) { /* 线程创建失败 */
        av_log(NULL, AV_LOG_FATAL, "SDL_CreateThread(): %s\n", SDL_GetError()); /* 记录 SDL 错误说明 */
fail: /* 本函数统一的失败清理标签（供前面所有 goto fail 汇聚） */
        stream_close(is); /* 关闭并释放半成品会话：内部会销毁队列、条件变量并 av_free(is) */
        return NULL; /* 向调用方报告打开失败 */
    }
    return is; /* 成功返回会话对象，调用方将其设为当前播放实例 */
}

/* ==========================================================================
 * 【段落起始：源文件 ffplay.c 第 3303 行】
 * 上一段（part_13）结束于第 3302 行（stream_open 之后的空行）。
 * 本段覆盖第 3303 行至第 3444 行，包含以下函数：
 *   1) stream_cycle_channel  —— 在同一类别（视频/音频/字幕）内循环切换到下一路流
 *   2) toggle_full_screen    —— 切换窗口全屏/窗口化
 *   3) toggle_audio_display  —— 在若干种音频可视化显示模式之间循环切换
 *   4) refresh_loop_wait_event —— 显示主循环：刷新画面并等待 SDL 事件
 *   5) seek_chapter          —— 按章节（chapter）前进/后退跳转
 * 第 3444 行是 event_loop 函数之前的原有注释行，属于本段；
 * 第 3445 行 static void event_loop(...) 不属于本段。
 * ========================================================================== */

/* --------------------------------------------------------------------------
 * stream_cycle_channel —— 循环切换到同一类别（codec_type）的下一路流
 *
 * 作用：
 *   当媒体文件中存在多路视频、多路音频或多路字幕时（例如多音轨电影、
 *   多角度视频、DVB 复用流中的多个节目），本函数在当前已选中的那一路之后，
 *   沿流表向后寻找同一类别（codec_type）的“下一路”可用流，
 *   关闭旧的分量（decoder/队列/线程）并按新 index 重新打开，
 *   从而实现“切换音轨 / 切换视频轨 / 切换字幕轨”的功能。
 *
 * 参数：
 *   is         —— 当前播放实例（VideoState），持有解复用上下文 ic、
 *                 各流的 index（video_stream / audio_stream / subtitle_stream）
 *                 以及“上一次使用的 index”（last_video_stream 等）。
 *   codec_type —— 要切换的流类别，取值为 AVMEDIA_TYPE_VIDEO /
 *                 AVMEDIA_TYPE_AUDIO / AVMEDIA_TYPE_SUBTITLE。
 *                 函数内部据此决定使用哪一组 index 字段。
 *
 * 返回值：
 *   无（void）。找不到同类别的其他流时直接 return，不改变任何状态。
 *
 * 与用户交互流程的关系：
 *   由 event_loop 中的键盘处理调用：按 'v'/'V' 切换视频流、
 *   按 'a'/'A' 切换音频流、按 't'/'T' 或 's'/'S' 切换字幕流。
 *   调用后新的分量会经由 stream_component_open 重建解码线程，
 *   画面/声音/字幕在下一帧刷新时自然切到新流。
 *
 * 关键设计点：
 *   - last_*_stream 记录“用户上次手动选择过的 index”，切换从该位置继续，
 *     使得用户的选择在切到别的流后仍能延续，而不是每次都从自动选中的流开始。
 *   - 对 MPEG-TS 这类带“节目（AVProgram）”概念的复用格式，
 *     只在当前节目包含的流里循环，避免切到其他节目的流上去。
 *   - 字幕流有特殊路径：绕完一圈后允许 stream_index = -1，
 *     即“关闭字幕”，让 ffplay 支持“无字幕”这一档。
 * -------------------------------------------------------------------------- */
static void stream_cycle_channel(VideoState *is, int codec_type) /* 函数定义：按 codec_type 在同类别内循环选流 */
{
    AVFormatContext *ic = is->ic;                     /* 解复用上下文局部别名；此处仅作可读性缓存，后续多处仍直接用 is->ic */
    int start_index, stream_index;                    /* start_index：本轮循环的起点（也是终止判据）；stream_index：正在尝试的候选流下标 */
    int old_index;                                    /* 当前正在使用的同类别流下标，切换时需要把它关闭 */
    AVStream *st;                                     /* 指向正在检测的候选流，用于读取 codecpar 判断类别与参数 */
    AVProgram *p = NULL;                              /* 当前视频流所属的节目（仅复用格式如 TS 才非空），用于把候选范围限制在本节目内 */
    int nb_streams = is->ic->nb_streams;              /* 默认参与遍历的流数量 = 文件全部流数；若找到节目则改为节目内流数量 */

    /* 依据 codec_type 取出对应的“上次选择 index”和“当前 index”。
     * 三个分支分别对应视频、音频、字幕；else 分支实际上即字幕（调用方只传这三类）。 */
    if (codec_type == AVMEDIA_TYPE_VIDEO) {           /* 分支一：切换视频轨 */
        start_index = is->last_video_stream;          /* 起点取用户上次手动选过的视频流；若从未手动选择则为自动探测得到的 index */
        old_index = is->video_stream;                 /* 记录当前视频流下标，稍后关闭它 */
    } else if (codec_type == AVMEDIA_TYPE_AUDIO) {    /* 分支二：切换音频轨 */
        start_index = is->last_audio_stream;          /* 起点取上次选择的音频流下标 */
        old_index = is->audio_stream;                 /* 记录当前音频流下标 */
    } else {                                          /* 分支三：其余情况即字幕轨 */
        start_index = is->last_subtitle_stream;       /* 起点取上次选择的字幕流下标（初始可为 -1，表示未选过） */
        old_index = is->subtitle_stream;              /* 记录当前字幕流下标（-1 表示当前没有字幕） */
    }
    stream_index = start_index;                       /* 候选指针从起点开始，后面在 for(;;) 中自增 */

    /* 若正在切换的不是视频、且当前已有视频流，则尝试定位“视频流所属的节目”。
     * 目的：DVB/MPEG-TS 等多节目复用流中，音频/字幕应当只在当前节目的流集合内循环，
     * 否则可能切到同复用器里另一个节目的音轨上，导致音画不匹配。 */
    if (codec_type != AVMEDIA_TYPE_VIDEO && is->video_stream != -1) { /* 仅音频/字幕切换、并且确实存在视频流时才做节目限定 */
        p = av_find_program_from_stream(ic, NULL, is->video_stream);  /* 从视频流反查所属节目；第二参 NULL 表示不设过滤条件 */
        if (p) {                                                      /* 文件确实带节目信息（TS 等）才收窄遍历范围 */
            nb_streams = p->nb_stream_indexes;                        /* 把遍历总数改为该节目包含的流个数 */
            for (start_index = 0; start_index < nb_streams; start_index++) /* 在节目内定位“当前 stream_index”对应的位置 */
                if (p->stream_index[start_index] == stream_index)     /* 节目内的原始流下标与当前下标相同即命中 */
                    break;                                            /* 命中则退出，start_index 变为节目内的相对序号 */
            if (start_index == nb_streams)                            /* 遍历完仍未找到（当前流不属于该节目） */
                start_index = -1;                                     /* 置 -1 表示起点无效，后续循环据此决定直接返回 */
            stream_index = start_index;                               /* 候选指针同步为节目内的相对起点 */
        }
    }

    /* 主搜索循环：从起点开始沿流表逐个前进，直到找到一个类别匹配、
     * 且参数可用的流（跳到 the_end），或者绕回起点/无候选而直接返回。 */
    for (;;) {                                        /* 无限循环，靠内部 return / goto the_end 退出 */
        if (++stream_index >= nb_streams)             /* 先自增到下一个候选；越过末尾则说明已绕到列表尾部 */
        {                                             /* 代码块左括号（ffplay 原风格：单独成行） */
            if (codec_type == AVMEDIA_TYPE_SUBTITLE)  /* 字幕的特殊路径：允许“轮到没有字幕”这一档 */
            {                                         /* 代码块左括号 */
                stream_index = -1;                    /* 用 -1 表示“不选任何字幕流”，即关闭字幕显示 */
                is->last_subtitle_stream = -1;        /* 记忆该选择，下次再按字幕切换键时从“无字幕”继续 */
                goto the_end;                         /* 直接跳到统一的关闭旧分量+打开新分量处 */
            }
            if (start_index == -1)                    /* 视频/音频：若起点无效（当前流不属于节目或没有可用起点） */
                return;                               /* 没有可切换的目标，保持现状直接返回 */
            stream_index = 0;                         /* 否则回卷到列表头部，继续绕圈查找 */
        }
        if (stream_index == start_index)              /* 已经绕了一整圈回到起点，说明除当前流外没有同类别的其他流 */
            return;                                   /* 无可切换目标，静默返回，不改动任何播放状态 */
        st = is->ic->streams[p ? p->stream_index[stream_index] : stream_index]; /* 取候选流对象：限定节目时用节目内映射，否则用原始下标 */
        if (st->codecpar->codec_type == codec_type) { /* 只有类别与用户请求一致（同为目标类型）的流才是候选 */
            /* check that parameters are OK */        /* 原有注释：检查该流的编解码参数是否可用 */
            switch (codec_type) {                     /* 按类别分别做参数有效性校验 */
            case AVMEDIA_TYPE_AUDIO:                  /* 音频：必须同时有采样率和声道数才可解码，否则跳过该流 */
                if (st->codecpar->sample_rate != 0 && /* 条件一：采样率非 0 */
                    st->codecpar->ch_layout.nb_channels != 0) /* 条件二：声道数非 0（新渠道布局 API） */
                    goto the_end;                     /* 参数齐全，认定为本轮选中的流 */
                break;                                /* 参数不全，放弃该候选，继续向后搜索 */
            case AVMEDIA_TYPE_VIDEO:                  /* 视频：不额外校验参数 */
            case AVMEDIA_TYPE_SUBTITLE:               /* 字幕：同样不校验， fall through */
                goto the_end;                         /* 只要类别匹配即选定该流 */
            default:                                  /* 其他类别（数据流等，正常不会到达） */
                break;                                /* 忽略，继续循环 */
            }
        }
    }
 the_end:                                             /* 标签：确定新流下标后统一收尾（前面用 goto 跳入）；行首单空格为源码原样缩进 */
    if (p && stream_index != -1)                      /* 若之前按节目内相对序号搜索，且不是“关闭字幕”的 -1 */
        stream_index = p->stream_index[stream_index]; /* 把节目内相对序号还原为 ic->streams 的真实全局下标 */
    av_log(NULL, AV_LOG_INFO, "Switch %s stream from #%d to #%d\n", /* 打印切换日志：类别名 + 旧下标 -> 新下标，便于用户确认切换结果 */
           av_get_media_type_string(codec_type),      /* 日志参数一：类别的可读字符串（"video"/"audio"/"subtitle"） */
           old_index,                                 /* 日志参数二：被替换掉的旧流下标 */
           stream_index);                             /* 日志参数三：即将打开的新流下标（-1 表示不再打开） */

    stream_component_close(is, old_index);            /* 关闭旧分量：停解码线程、释放队列与解码上下文 */
    stream_component_open(is, stream_index);          /* 打开新分量（含重建解码器/线程/同步状态）；-1 表示该类别被关闭 */
}

/* --------------------------------------------------------------------------
 * toggle_full_screen —— 切换全屏 / 窗口模式
 *
 * 作用：
 *   翻转全局开关 is_full_screen，并立即把 SDL 窗口设置为
 *   “桌面全屏（SDL_WINDOW_FULLSCREEN_DESKTOP）”或“普通窗口（0）”。
 *   桌面全屏使用当前桌面分辨率，不改变显示模式的刷新率/位深，
 *   因此不会像独占全屏那样引起屏幕黑闪或模式切换。
 *
 * 参数：
 *   is —— 当前播放实例；本函数并未实际使用它（签名与其他 toggle 类回调保持一致）。
 *
 * 返回值：无（void）。
 *
 * 与用户交互流程的关系：
 *   由 event_loop 中按下 'f' / 'F' 键时调用，是 ffplay 唯一的全屏入口。
 *   全屏状态改变后，窗口尺寸变化会触发 SDL_WINDOWEVENT 相关处理，
 *   进而由 video_refresh / event_loop 重新计算屏幕（Screen）尺寸与缩放，
 *   必要时重建 renderer 的输出视口，使画面按新分辨率重新适配。
 * -------------------------------------------------------------------------- */
static void toggle_full_screen(VideoState *is)       /* 函数定义：全屏状态取反并应用到 SDL 窗口 */
{
    is_full_screen = !is_full_screen;                 /* 翻转全局全屏标志（该标志同时影响 event_loop 里窗口事件的处理） */
    SDL_SetWindowFullscreen(window, is_full_screen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); /* 对全局主窗口应用：新值为桌面全屏，否则传 0 回到窗口模式 */
}

/* --------------------------------------------------------------------------
 * toggle_audio_display —— 在几种显示模式之间循环切换
 *
 * 作用：
 *   把 is->show_mode 在 SHOW_MODE_VIDEO / SHOW_MODE_SSDL_WAVEFORM /
 *   SHOW_MODE_RDFT / SHOW_MODE_NONE（以枚举 SHOW_MODE_NB 为模）之间循环推进，
 *   跳过当前媒体不支持的模式：
 *     - 没有视频流（is->video_st 为空）时跳过 SHOW_MODE_VIDEO；
 *     - 没有音频流（is->audio_st 为空）时跳过所有非 VIDEO 的模式（波形/频谱）。
 *   这样在纯音频文件上不会切到“黑屏视频模式”，在无音频视频上不会切到波形。
 *
 * 参数：
 *   is —— 当前播放实例，读写其 show_mode 与 force_refresh 字段。
 *
 * 返回值：无（void）。
 *
 * 与用户交互流程的关系：
 *   由 event_loop 中按下 'w' / 'W' 键时调用。
 *   设置 force_refresh = 1 保证即使处于暂停状态，下一轮
 *   refresh_loop_wait_event 也会立刻调用 video_refresh 重绘，
 *   让用户马上看到显示模式的变化效果。
 * -------------------------------------------------------------------------- */
static void toggle_audio_display(VideoState *is)     /* 函数定义：循环切换画面/波形/频谱显示模式 */
{
    int next = is->show_mode;                        /* 从当前模式出发试探下一个候选 */
    do {                                             /* do-while：至少前进一次，实现“按下即切换”的语义 */
        next = (next + 1) % SHOW_MODE_NB;            /* 在枚举总数取模，循环遍历所有显示模式 */
    } while (next != is->show_mode && (next == SHOW_MODE_VIDEO && !is->video_st || next != SHOW_MODE_VIDEO && !is->audio_st)); /* 继续跳过的条件：尚未回到原模式，并且该模式因缺少视频流/音频流而不可用 */
    if (is->show_mode != next) {                     /* 只有确实找到了不同的可用模式才生效（例如只有一种模式可用时保持不变） */
        is->force_refresh = 1;                       /* 强制下一帧刷新，暂停状态下也能立即看到新模式 */
        is->show_mode = next;                        /* 提交新模式，video_display 会据此选择绘制画面还是波形 */
    }
}

/* --------------------------------------------------------------------------
 * refresh_loop_wait_event —— 显示主循环：刷新视频并等待下一个事件
 *
 * 作用：
 *   这是 ffplay 播放期间“每一帧都要走一遍”的心跳函数，被 event_loop 反复调用。
 *   行为分三步：
 *     1) 先 SDL_PumpEvents 收集系统事件；
 *     2) 只要事件队列为空（SDL_PeepEvents 取不到事件），就在这个等待循环里
 *        持续做“隐藏鼠标指针 + 休眠 + 调用 video_refresh 刷新画面”的工作；
 *     3) 一旦有事件到达就返回，把事件通过出参 event 交给 event_loop 分派。
 *   因此视频刷新频率与事件响应被统一在同一个循环中：既保证画面按
 *   REFRESH_RATE 的节奏推进，又保证按键/窗口消息能被及时取出。
 *
 * 参数：
 *   is    —— 当前播放实例，读取 show_mode / paused / force_refresh，
 *             并由 video_refresh 内部推进主时钟、出队帧与图像。
 *   event —— 输出参数：返回取到的第一个 SDL 事件（任何类型，从
 *             SDL_FIRSTEVENT 到 SDL_LASTEVENT 的完整范围）。
 *
 * 返回值：无（void）。函数只有在成功取到一个事件后才返回。
 *
 * 关键细节：
 *   - remaining_time 由 video_refresh 回填：表示“距离下一帧该显示的时刻
 *     还剩多少秒”，下一轮据此休眠，从而实现与音视频时钟对齐的帧节流。
 *   - 暂停时（is->paused）默认不再刷新，除非 force_refresh 被置 1
 *     （拖动进度条、切换显示模式等都会置该标志），既省 CPU 又能保证界面更新。
 *   - 鼠标指针在用户长时间（CURSOR_HIDE_DELAY）无操作后自动隐藏，
 *     一旦有新事件（说明用户在操作）由 event_loop 重新显示。
 * -------------------------------------------------------------------------- */
static void refresh_loop_wait_event(VideoState *is, SDL_Event *event) { /* 函数定义：先刷帧后等事件，直到取到事件才返回 */
    double remaining_time = 0.0;                     /* 距离下次刷新的剩余等待秒数；初值 0 表示首轮不休眠 */
    SDL_PumpEvents();                                /* 把操作系统消息汇总进 SDL 事件队列（本函数入口先泵一次） */
    while (!SDL_PeepEvents(event, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT)) { /* 尝试取出 1 个事件并移出队列；返回 0（无事件）时进入循环体继续刷帧 */
        if (!cursor_hidden && av_gettime_relative() - cursor_last_shown > CURSOR_HIDE_DELAY) { /* 指针当前可见，且距上次显示已超过隐藏延时（用户无操作） */
            SDL_ShowCursor(0);                       /* 隐藏鼠标指针，避免全屏观影时遮挡画面 */
            cursor_hidden = 1;                       /* 记录已隐藏，避免重复调用 */
        }
        if (remaining_time > 0.0)                    /* 上一轮 video_refresh 给出了正值的等待时长 */
            av_usleep((int64_t)(remaining_time * 1000000.0)); /* 按秒换算为微秒休眠，把 CPU 让出并对齐帧节奏 */
        remaining_time = REFRESH_RATE;               /* 默认下一轮的刷新间隔（video_refresh 若判定有帧要出队会把它改小/置 0） */
        if (is->show_mode != SHOW_MODE_NONE && (!is->paused || is->force_refresh)) /* 有显示需求（非 NONE），且未暂停或被强制要求刷新 */
            video_refresh(is, &remaining_time);      /* 推进主时钟、出队音频/视频/字幕帧并上屏，同时回填新的剩余等待时间 */
        SDL_PumpEvents();                            /* 刷完一帧后再次泵事件，供 while 条件判断是否有事件可返回 */
    }
}

/* --------------------------------------------------------------------------
 * seek_chapter —— 按章节（chapter）跳转播放位置
 *
 * 作用：
 *   根据当前主时钟位置定位“正在播放第几章”，再按增量 incr 前进或后退若干章，
 *   最终把播放位置 seek 到目标章节的起始时间戳上。
 *
 * 参数：
 *   is   —— 当前播放实例，提供主时钟与解复用上下文（含 chapters 数组）。
 *   incr —— 章节增量，通常为 +1（下一章）或 -1（上一章），也可为更大绝对值。
 *
 * 返回值：无（void）。若文件没有章节信息、或目标章节号越界，则什么都不做。
 *
 * 与用户交互流程的关系：
 *   由 event_loop 中按下 Ctrl+Left（上一章）/ Ctrl+Right（下一章）时调用，
 *   是 ffplay 提供的“分段跳转”能力，常见于 DVD 风格带章节的 MKV/MOV 文件。
 *
 * 实现要点：
 *   - 时间基统一：主时钟是秒（double），先乘 AV_TIME_BASE 变成微秒整数；
 *     章节的 start 使用各自 ch->time_base，故用 av_compare_ts / av_rescale_q
 *     在 AV_TIME_BASE_Q（1/1000000 秒）与章节时间基之间比较和换算。
 *   - 定位循环结束后 i 指向“第一个起点大于当前位置的章节”，故先 i-- 回到
 *     “当前正在播放的章节”，再加 incr 得到目标章节。
 * -------------------------------------------------------------------------- */
static void seek_chapter(VideoState *is, int incr)   /* 函数定义：按 incr 在当前章节列表上前后跳转 */
{
    int64_t pos = get_master_clock(is) * AV_TIME_BASE; /* 取主时钟（秒）并换算为微秒整数，作为与章节起点比较的位置 */
    int i;                                           /* 章节索引，循环变量 */

    if (!is->ic->nb_chapters)                        /* 文件中没有任何章节信息 */
        return;                                      /* 无从跳转，直接返回（用户按键无效果） */

    /* find the current chapter */                    /* 原有注释：查找当前所处的章节 */
    for (i = 0; i < is->ic->nb_chapters; i++) {      /* 按章节表顺序（通常已按时间排序）线性扫描 */
        AVChapter *ch = is->ic->chapters[i];         /* 取第 i 个章节对象 */
        if (av_compare_ts(pos, AV_TIME_BASE_Q, ch->start, ch->time_base) < 0) { /* 当前位置早于本章节起点（跨时间基比较，结果 <0） */
            i--;                                     /* 说明当前章节是前一个，索引回退 */
            break;                                   /* 已定位，退出扫描 */
        }
    }

    i += incr;                                       /* 应用增量：+1 下一章，-1 上一章 */
    i = FFMAX(i, 0);                                 /* 下限夹到 0，避免从第一章再后退时出现负索引 */
    if (i >= is->ic->nb_chapters)                    /* 目标章节超出最后一章 */
        return;                                      /* 不做跳转，保持在文件末尾附近播放 */

    av_log(NULL, AV_LOG_VERBOSE, "Seeking to chapter %d.\n", i); /* 详细级别日志：告知将跳转到第 i 章 */
    stream_seek(is, av_rescale_q(is->ic->chapters[i]->start, is->ic->chapters[i]->time_base, /* 发起跳转：把目标章节起点由章节时间基… */
                                 AV_TIME_BASE_Q), 0, 0); /* …换算为微秒时间基（AV_TIME_BASE_Q）作为目标位置；后两参 rel=0（绝对位置）、use_backward=0 */
}

/* handle an event sent by the GUI */                 /* 原有注释：下面是处理 GUI（SDL）发来的事件的函数 event_loop，该函数本体不属于本段 */
/*
 * =====================================================================================
 *  function: event_loop(VideoState *cur_stream)
 *  作用：ffplay 的“主事件循环 / 交互总调度器”，对应源码 ffplay.c 原第 3445~3641 行。
 *
 *  【整体流程】
 *   1) 本函数是一个永不自然返回的 for(;;) 死循环，由 main() 中在首次推流成功后调用一次，
 *      此后一直运行，直到某个分支调用 do_exit() 直接结束进程（或在异常路径中返回）。
 *   2) 每一轮循环先调用 refresh_loop_wait_event()：该函数内部会不断刷新视频画面、
 *      处理鼠标指针自动隐藏（CURSOR_HIDE_DELAY），并在 picture/字幕队列等到信号后
 *      取出一个 SDL_Event 填入 event，因此这里是“先出画面、再等事件”的节奏。
 *   3) 拿到事件后按 event.type 大类做一级 switch：
 *         SDL_KEYDOWN          键盘按下（内部再做按键值的二级 switch，是功能最多的一支）
 *         SDL_MOUSEBUTTONDOWN  鼠标按键按下（左键双击全屏、右键拖动定位）
 *         SDL_MOUSEMOTION      鼠标移动（按住右键拖动即“拖动进度条”式定位）
 *         SDL_WINDOWEVENT      窗口尺寸变化 / 需要重绘
 *         SDL_QUIT / FF_QUIT_EVENT  窗口关闭请求、ffplay 自定义退出事件
 *   4) 大部分操作最终都落到几个工具函数上：
 *         do_exit()              统一清理并退出进程
 *         toggle_full_screen()   全屏 / 窗口切换
 *         toggle_pause()         暂停 / 继续
 *         toggle_mute()          静音开关
 *         update_volume()        按步长增减音量
 *         step_to_next_frame()   逐帧步进
 *         stream_cycle_channel() 在同类型（视频/音频/字幕）多条流之间循环切换
 *         seek_chapter()         按章节号跳转
 *         stream_seek()          真正执行定位（第四个参数 rel: 1=相对字节, 0=按时间戳）
 *         get_master_clock()     取主时钟（音频主时钟或外部时钟）当前秒值
 *         frame_queue_last_pos() 取队列中最后一帧在文件中的字节偏移
 * =====================================================================================
 */
static void event_loop(VideoState *cur_stream)  /* 事件循环入口，cur_stream 为当前唯一播放流上下文 */
{
    SDL_Event event;  /* 承载本次从 SDL 事件队列取出并处理的事件 */
    double incr, pos, frac;  /* incr:相对定位增量(秒,按字节模式下换算为字节) pos:定位目标位置 frac:鼠标横向位置占比 */

    for (;;) {  /* 无限循环：正常退出只发生在 do_exit() 中（其内部直接结束进程） */
        double x;  /* 本事件对应的鼠标水平像素坐标，用于把鼠标位置换算成播放百分比 */
        refresh_loop_wait_event(cur_stream, &event);  /* 刷新显示并阻塞等待一个事件填充 event */
        switch (event.type) {  /* 一级分发：按 SDL 事件大类处理 */

        /* -------------------------------------------------------------------------
         * 【SDL_KEYDOWN 键盘按下】
         * ffplay 绝大多数交互功能都在这里。首先处理“无条件退出”的情况：
         *   - 命令行带了 -exitonkeydown（exit_on_keydown 非 0）：按任意键即退出；
         *   - 无论是否带该选项，Esc 与 q 都约定为退出键。
         * 之后若窗口宽度还未确定（cur_stream->width 为 0，说明 read_thread 仍在初始化、
         * 尚未探测出视频参数），则用 continue 跳过本轮，避免对无效尺寸做操作。
         * ----------------------------------------------------------------------- */
        case SDL_KEYDOWN:
            if (exit_on_keydown || event.key.keysym.sym == SDLK_ESCAPE || event.key.keysym.sym == SDLK_q) {  /* -exitonkeydown 开启时任意键退出；否则 Esc、q 退出 */
                do_exit(cur_stream);  /* 释放各流资源、关闭 SDL 并结束进程 */
                break;  /* 理论上不可达（do_exit 内部退出进程），保留原逻辑 */
            }
            // If we don't yet have a window, skip all key events, because read_thread might still be initializing...
            if (!cur_stream->width)  /* 窗口/视频宽度尚未就绪，说明解码线程还在初始化 */
                continue;  /* 丢弃本次按键，直接进入下一轮等待 */
            switch (event.key.keysym.sym) {  /* 二级分发：按具体按键值处理 */

            /* ------------------ 【f】全屏切换 ------------------
             * f 键：在全屏与窗口模式之间切换；切换后强制重绘一帧，
             * 以便按新的屏幕尺寸重建纹理与缩放。 */
            case SDLK_f:
                toggle_full_screen(cur_stream);  /* 切换全屏/窗口状态（内部处理 SDL_DisplayMode 与屏幕尺寸） */
                cur_stream->force_refresh = 1;  /* 置刷新标志，促使显示线程重画当前帧 */
                break;

            /* ------------------ 【p / 空格】暂停与继续 ------------------
             * p 键和空格键等价：暂停时把播放状态置为 PAUSED，
             * 继续时恢复播放并刷新主时钟，避免暂停造成的时间跳变。 */
            case SDLK_p:
            case SDLK_SPACE:
                toggle_pause(cur_stream);  /* 在 PAUSED 与其它状态间切换，并相应刷新视频时钟 */
                break;

            /* ------------------ 【m】静音开关 ------------------
             * m 键：把音量为 0 与上次正常音量互相切换（toggle_mute 内部实现）。 */
            case SDLK_m:
                toggle_mute(cur_stream);  /* 静音/取消静音，内部记录取消静音前的音量 */
                break;

            /* ------------------ 【0 / 小键盘 *】音量增大 ------------------
             * 数字 0 与小键盘乘号：音量乘以步长 SDL_VOLUME_STEP 的倒数关系向上加，
             * sign 传 1 表示增大，步长 0.75（上限 SDL_MIX_MAXVOLUME）。 */
            case SDLK_KP_MULTIPLY:
            case SDLK_0:
                update_volume(cur_stream, 1, SDL_VOLUME_STEP);  /* sign=1：按 SDL_VOLUME_STEP(0.75) 提高音量 */
                break;

            /* ------------------ 【9 / 小键盘 /】音量减小 ------------------
             * 数字 9 与小键盘除号：sign 传 -1 表示音量下调一个步长。 */
            case SDLK_KP_DIVIDE:
            case SDLK_9:
                update_volume(cur_stream, -1, SDL_VOLUME_STEP);  /* sign=-1：按步长降低音量 */
                break;

            case SDLK_s: // S: Step to next frame
                step_to_next_frame(cur_stream);  /* s 键：暂停状态下向前推进一帧（逐帧查看） */
                break;

            /* ------------------ 【a / v / c / t】切换同类流（轨道切换） ------------------
             * stream_cycle_channel 会在同 codec_type 的候选流列表里循环取下一条，
             * 并重建对应的解码队列与解码线程，相当于“切换音轨 / 视频轨 / 字幕轨”。
             *   a：切换音频流
             *   v：切换视频流
             *   t：切换字幕流
             *   c：视频、音频、字幕依次各切一条（一次性轮换所有类型的流） */
            case SDLK_a:
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_AUDIO);  /* 切换到下一条音频流 */
                break;
            case SDLK_v:
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_VIDEO);  /* 切换到下一条视频流 */
                break;
            case SDLK_c:
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_VIDEO);  /* c 键第一步：切换视频流 */
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_AUDIO);  /* c 键第二步：切换音频流 */
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_SUBTITLE);  /* c 键第三步：切换字幕流 */
                break;
            case SDLK_t:
                stream_cycle_channel(cur_stream, AVMEDIA_TYPE_SUBTITLE);  /* 切换到下一条字幕流 */
                break;

            /* ------------------ 【w】切换显示模式 / 滤镜 ------------------
             * 处于视频显示模式且还有未用过的视频滤镜时：把 vfilter_idx 递增，
             * 即换用下一个 SDL 视频滤镜（如不同缩放算法）；
             * 若已经是最后一个滤镜（或非视频显示模式），则把滤镜索引归零，
             * 并用 toggle_audio_display 在“视频画面”与“音频波形/频谱”之间切换显示。 */
            case SDLK_w:
                if (cur_stream->show_mode == SHOW_MODE_VIDEO && cur_stream->vfilter_idx < nb_vfilters - 1) {  /* 视频模式且不是最后一个滤镜 */
                    if (++cur_stream->vfilter_idx >= nb_vfilters)  /* 索引自增并做越界保护 */
                        cur_stream->vfilter_idx = 0;  /* 越界则回到第一个滤镜（实际已被上面条件排除，保留原判断） */
                } else {
                    cur_stream->vfilter_idx = 0;  /* 滤镜索引复位 */
                    toggle_audio_display(cur_stream);  /* 在视频显示与音频波形显示之间切换 */
                }
                break;

            /* ------------------ 【PageUp / PageDown】章节跳转，无章节则跳 10 分钟 ------------------
             * 若文件章节数 <= 1（相当于没有可用章节），退化为时间跳转：
             * PageUp 前进 600 秒，PageDown 后退 600 秒，通过 goto do_seek 复用统一定位代码；
             * 否则调用 seek_chapter 跳到下一/上一章的起始时间。 */
            case SDLK_PAGEUP:
                if (cur_stream->ic->nb_chapters <= 1) {  /* 没有章节信息 */
                    incr = 600.0;  /* 改为向前 600 秒（10 分钟） */
                    goto do_seek;  /* 跳到下面的统一定位处理 */
                }
                seek_chapter(cur_stream, 1);  /* 向后跳到下一个章节的起始位置 */
                break;
            case SDLK_PAGEDOWN:
                if (cur_stream->ic->nb_chapters <= 1) {  /* 没有章节信息 */
                    incr = -600.0;  /* 改为向后 600 秒 */
                    goto do_seek;  /* 跳到统一定位处理 */
                }
                seek_chapter(cur_stream, -1);  /* 向前跳到上一个章节 */
                break;

            /* ------------------ 【左 / 右 / 上 / 下】时间（或字节）定位 ------------------
             * 四个方向键只是设定增量 incr，然后统一进入 do_seek 标签执行定位：
             *   左：回退 seek_interval 秒（未设置 -seek_interval 时默认 10 秒）
             *   右：前进 seek_interval 秒（默认 10 秒）
             *   上：前进 60 秒
             *   下：回退 60 秒
             * do_seek 内部再区分“按字节定位”(-seek_by_bytes) 与“按时间戳定位”两种方式。 */
            case SDLK_LEFT:
                incr = seek_interval ? -seek_interval : -10.0;  /* 后退：优先使用用户设定的 -seek_interval */
                goto do_seek;  /* 进入统一定位处理 */
            case SDLK_RIGHT:
                incr = seek_interval ? seek_interval : 10.0;  /* 前进：优先使用用户设定的 -seek_interval */
                goto do_seek;  /* 进入统一定位处理 */
            case SDLK_UP:
                incr = 60.0;  /* 前进 1 分钟 */
                goto do_seek;  /* 进入统一定位处理 */
            case SDLK_DOWN:
                incr = -60.0;  /* 后退 1 分钟；随后自然落入下面的 do_seek 标签 */
            do_seek:
                    if (seek_by_bytes) {  /* -seek_by_bytes 模式：以文件字节偏移定位（适用于无时间戳的裸流） */
                        pos = -1;  /* 先置为“未知”，再依次尝试从队列与 IO 处取得当前位置 */
                        if (pos < 0 && cur_stream->video_stream >= 0)  /* 有视频流时 */
                            pos = frame_queue_last_pos(&cur_stream->pictq);  /* 取已入队最后一帧的字节偏移 */
                        if (pos < 0 && cur_stream->audio_stream >= 0)  /* 视频位置仍未知且有音频流 */
                            pos = frame_queue_last_pos(&cur_stream->sampq);  /* 取音频样本队列最后一帧的字节偏移 */
                        if (pos < 0)  /* 队列里也没有可用偏移 */
                            pos = avio_tell(cur_stream->ic->pb);  /* 退化为取输入上下文当前读取位置 */
                        if (cur_stream->ic->bit_rate)  /* 容器给出了平均码率 */
                            incr *= cur_stream->ic->bit_rate / 8.0;  /* 秒数换算为字节数：秒 × 字节/秒 */
                        else
                            incr *= 180000.0;  /* 码率未知时使用 180000 字节/秒（1.44Mbps）的粗略估计 */
                        pos += incr;  /* 目标字节 = 当前字节 + 增量字节 */
                        stream_seek(cur_stream, pos, incr, 1);  /* 第 4 个参数 rel=1：按字节相对定位 */
                    } else {  /* 默认模式：按时间戳（微秒）定位 */
                        pos = get_master_clock(cur_stream);  /* 以主时钟当前秒值作为基准位置 */
                        if (isnan(pos))  /* 主时钟尚不可用（例如刚启动、音频未初始化） */
                            pos = (double)cur_stream->seek_pos / AV_TIME_BASE;  /* 用上次 seek_pos（微秒）换算为秒 */
                        pos += incr;  /* 叠加增量得到目标秒值 */
                        if (cur_stream->ic->start_time != AV_NOPTS_VALUE && pos < cur_stream->ic->start_time / (double)AV_TIME_BASE)  /* 不能早于媒体起始时间 */
                            pos = cur_stream->ic->start_time / (double)AV_TIME_BASE;  /* 夹到起始时间处 */
                        stream_seek(cur_stream, (int64_t)(pos * AV_TIME_BASE), (int64_t)(incr * AV_TIME_BASE), 0);  /* 秒转微秒后发起定位，rel=0 表示按时间戳 */
                    }
                break;

            default:
                break;  /* 其余按键（如 Ctrl、Shift、未映射的功能键）不做任何处理 */
            }
            break;  /* SDL_KEYDOWN 分支处理结束，回到循环顶部等待下一个事件 */

        /* -------------------------------------------------------------------------
         * 【SDL_MOUSEBUTTONDOWN 鼠标按下】
         *   - 若命令行带 -exitonmousedown（exit_on_mousedown 非 0）：按下即退出；
         *   - 左键：实现“双击切换全屏”。由于不依赖 SDL 的 double-click 事件，
         *     这里用 static 变量记录上次左键按下时刻，两次间隔 <= 0.5 秒（500000 微秒）
         *     即视为双击，执行全屏切换并把计时清零；否则仅记录本次时刻。
         *   - 本 case 之后没有 break，会“贯穿(fall through)”到 SDL_MOUSEMOTION，
         *     从而复用“显示鼠标指针 + 右键定位”的处理代码。
         * ----------------------------------------------------------------------- */
        case SDL_MOUSEBUTTONDOWN:
            if (exit_on_mousedown) {  /* -exitonmousedown 开启时，任意鼠标按下即退出 */
                do_exit(cur_stream);  /* 统一退出流程 */
                break;
            }
            if (event.button.button == SDL_BUTTON_LEFT) {  /* 只处理左键的双击逻辑 */
                static int64_t last_mouse_left_click = 0;  /* 函数级静态变量：跨多次事件保存上次左键按下时刻（微秒） */
                if (av_gettime_relative() - last_mouse_left_click <= 500000) {  /* 与上次间隔不超过 0.5 秒，判定为双击 */
                    toggle_full_screen(cur_stream);  /* 双击左键：切换全屏 */
                    cur_stream->force_refresh = 1;  /* 请求重绘以适应新尺寸 */
                    last_mouse_left_click = 0;  /* 清零，避免三连击被再次判成双击 */
                } else {
                    last_mouse_left_click = av_gettime_relative();  /* 首次按下：记录时间戳等待第二次按下 */
                }
            }
        /* -------------------------------------------------------------------------
         * 【SDL_MOUSEMOTION 鼠标移动】（同时承接 SDL_MOUSEBUTTONDOWN 的贯穿）
         *   1) 若鼠标指针此前因长时间静止被自动隐藏，则重新显示并更新 cursor_last_shown，
         *      该时间戳由 refresh_loop_wait_event 用于判断何时再次隐藏光标；
         *   2) 只有在“右键按下”的情况下才做定位：
         *        - 鼠标按下事件：仅当事件按钮是右键才继续，否则 break；
         *        - 鼠标移动事件：仅当按下状态包含右键掩码 SDL_BUTTON_RMASK 才继续；
         *      取到的水平坐标 x 将换算为播放进度百分比 frac = x / 窗口宽度。
         *   3) 定位方式二选一：
         *        - 按字节定位模式或时长未知：直接按 x/宽度 比例乘文件总字节数定位；
         *        - 否则：按比例换算时间戳，并在日志中打印目标时间与总时长，便于用户确认。 */
        case SDL_MOUSEMOTION:
            if (cursor_hidden) {  /* 光标当前处于隐藏状态 */
                SDL_ShowCursor(1);  /* 重新显示系统鼠标指针 */
                cursor_hidden = 0;  /* 更新全局隐藏标志 */
            }
            cursor_last_shown = av_gettime_relative();  /* 记录指针最近一次可见时刻，用于再次自动隐藏计时 */
            if (event.type == SDL_MOUSEBUTTONDOWN) {  /* 事件来源是“按下” */
                if (event.button.button != SDL_BUTTON_RIGHT)  /* 非右键（左键已在上面处理过）*/
                    break;  /* 不做定位，直接结束本事件 */
                x = event.button.x;  /* 取按下位置的横坐标 */
            } else {  /* 事件来源是“移动” */
                if (!(event.motion.state & SDL_BUTTON_RMASK))  /* 移动时未按住右键 */
                    break;  /* 仅移动不做定位 */
                x = event.motion.x;  /* 取移动位置的横坐标 */
            }
                if (seek_by_bytes || cur_stream->ic->duration <= 0) {  /* 按字节定位模式，或容器时长未知 */
                    uint64_t size =  avio_size(cur_stream->ic->pb);  /* 取输入文件总字节数 */
                    stream_seek(cur_stream, size*x/cur_stream->width, 0, 1);  /* 按横向比例换算字节偏移并定位（rel=1） */
                } else {  /* 常规：按时长比例换算时间戳定位 */
                    int64_t ts;  /* 目标时间戳（微秒） */
                    int ns, hh, mm, ss;  /* 目标位置对应的总秒数及时/分/秒，仅用于日志显示 */
                    int tns, thh, tmm, tss;  /* 媒体总时长对应的总秒数及时/分/秒 */
                    tns  = cur_stream->ic->duration / 1000000LL;  /* 容器总时长：微秒转秒 */
                    thh  = tns / 3600;  /* 总时长：小时 */
                    tmm  = (tns % 3600) / 60;  /* 总时长：分钟 */
                    tss  = (tns % 60);  /* 总时长：秒 */
                    frac = x / cur_stream->width;  /* 鼠标横坐标占窗口宽度的比例，即目标播放百分比 */
                    ns   = frac * tns;  /* 目标位置的总秒数 */
                    hh   = ns / 3600;  /* 目标：小时 */
                    mm   = (ns % 3600) / 60;  /* 目标：分钟 */
                    ss   = (ns % 60);  /* 目标：秒 */
                    av_log(NULL, AV_LOG_INFO,  /* 把即将跳转到的百分比与时间打印到日志，给用户操作反馈 */
                           "Seek to %2.0f%% (%2d:%02d:%02d) of total duration (%2d:%02d:%02d)       \n", frac*100,
                            hh, mm, ss, thh, tmm, tss);
                    ts = frac * cur_stream->ic->duration;  /* 比例换算为微秒时间戳 */
                    if (cur_stream->ic->start_time != AV_NOPTS_VALUE)  /* 若起始时间非 0 */
                        ts += cur_stream->ic->start_time;  /* 相对时长需加上起始偏移才是绝对时间戳 */
                    stream_seek(cur_stream, ts, 0, 0);  /* 按绝对时间戳发起定位 */
                }
            break;  /* 鼠标事件处理结束 */

        /* -------------------------------------------------------------------------
         * 【SDL_WINDOWEVENT 窗口事件】
         *   - SIZE_CHANGED：窗口尺寸改变（用户拖拽边框或全屏切换），把新宽高同步到
         *     全局 screen_width/screen_height 与播放流 cur_stream->width/height，
         *     并销毁旧的可视化纹理（vis_texture，音频波形用）以便按新尺寸重建；
         *     若启用了 Vulkan 渲染器则同步调整其交换链尺寸。
         *     该 case 有意不写 break，会贯穿到 EXPOSED 一起置刷新标志。
         *   - EXPOSED：窗口被遮挡后重新露出，需要强制重绘一帧。
         * ----------------------------------------------------------------------- */
        case SDL_WINDOWEVENT:
            switch (event.window.event) {  /* 二级分发：按窗口子事件处理 */
                case SDL_WINDOWEVENT_SIZE_CHANGED:
                    screen_width  = cur_stream->width  = event.window.data1;  /* 同步新宽度到全局与播放流 */
                    screen_height = cur_stream->height = event.window.data2;  /* 同步新高度到全局与播放流 */
                    if (cur_stream->vis_texture) {  /* 存在音频可视化纹理 */
                        SDL_DestroyTexture(cur_stream->vis_texture);  /* 销毁旧纹理，尺寸已不匹配 */
                        cur_stream->vis_texture = NULL;  /* 置空，下一次显示时按新尺寸重建 */
                    }
                    if (vk_renderer)  /* 使用 Vulkan 渲染后端时 */
                        vk_renderer_resize(vk_renderer, screen_width, screen_height);  /* 同步重建 swapchain/渲染目标 */
                case SDL_WINDOWEVENT_EXPOSED:
                    cur_stream->force_refresh = 1;  /* 请求重绘当前帧（SIZE_CHANGED 贯穿至此） */
            }
            break;  /* SDL_WINDOWEVENT 分支结束 */

        /* -------------------------------------------------------------------------
         * 【SDL_QUIT / FF_QUIT_EVENT 退出请求】
         *   SDL_QUIT        ：用户点击窗口关闭按钮或系统请求退出（如 WM_DELETE）；
         *   FF_QUIT_EVENT   ：ffplay 自定义事件（SDL_USEREVENT+2），由内部逻辑产生，
         *                     例如命令行交互线程收到退出指令、或流读取线程结束时投递，
         *                     用于把“非 GUI 线程的退出意愿”转交给本事件循环。
         * 两者一律走统一退出流程 do_exit()（内部会取消并 join 各线程、释放资源后 exit）。
         * ----------------------------------------------------------------------- */
        case SDL_QUIT:
        case FF_QUIT_EVENT:
            do_exit(cur_stream);  /* 清理音频/视频/字幕队列与解码线程，关闭 SDL 并结束进程 */
            break;
        default:
            break;  /* 其它事件（如 SDL_USEREVENT 系的刷新/流结束事件）由 refresh_loop_wait_event 消化，这里忽略 */
        }
    }
}

/* ==========================================================================
 * 第 16 段（对应 ffplay.c 原文件 3642-3805 行）
 * 内容：命令行选项处理回调 + 选项定义表 options[]
 * --------------------------------------------------------------------------
 * ffplay 的 main() 会调用 parse_options() / parse_optgroup() 遍历 argv，
 * 每解析到一个 "-xxx" 选项，就在下面的 options[] 表里按名字查表（OptionDef）：
 *   1) 若该条目的 type == OPT_TYPE_FUNC，则把参数交给 u.func_arg 指向的
 *      回调函数（即本段前半部分定义的 opt_width / opt_height / ... ）；
 *   2) 否则由通用代码按 type（BOOL/STRING/INT/INT64/FLOAT/DOUBLE/TIME）
 *      把参数字符串转换后直接写入 u.dst_ptr 指向的全局变量。
 * 因此本段属于"命令行翻译层"：它不参与解码、同步或渲染，只负责把命令行
 * 文本变成全局变量的取值，真正的播放逻辑在文件前半部分。
 * 回调统一签名 int f(void *optctx, const char *opt, const char *arg)：
 *   optctx —— 选项上下文（ffplay 基本不用）；
 *   opt    —— 命令行里写的选项名（可能带后缀，如 "-c:v"）；
 *   arg    —— 等号后或空格后的参数字符串；
 *   返回值 —— 0 成功，负数为 AVERROR 错误码，会导致参数解析中止。
 * ========================================================================== */
static int opt_width(void *optctx, const char *opt, const char *arg)  /* 选项 -x 的回调：解析并设置窗口显示宽度 */
{
    double num;  /* 统一用 double 承接 parse_number 的解析结果 */
    int ret = parse_number(opt, arg, OPT_TYPE_INT64, 1, INT_MAX, &num);  /* 按 INT64 类型解析参数，合法范围 1 ~ INT_MAX，越界返回错误 */
    if (ret < 0)  /* 参数非数字或超出范围 */
        return ret;  /* 把负数 AVERROR 错误码原样回传给选项解析框架 */

    screen_width = num;  /* double 隐式截断为 int 后写入全局 screen_width（渲染/SDL 窗口宽度） */
    return 0;  /* 返回 0 表示该选项处理成功 */
}

/* ----------------------------------------------------------------------
 * opt_height —— 窗口高度回调
 * 与 opt_width 完全同构，区别仅在于结果写入全局 screen_height。
 * 注意：它在选项表里绑定的选项名是 "-y"（见 3754 行），
 *       "height" 只是 -h 帮助里显示的参数名提示，并非选项名。
 * ---------------------------------------------------------------------- */
static int opt_height(void *optctx, const char *opt, const char *arg)  /* 选项 -y 的回调：解析并设置窗口显示高度 */
{
    double num;  /* 承接解析结果的临时 double 变量 */
    int ret = parse_number(opt, arg, OPT_TYPE_INT64, 1, INT_MAX, &num);  /* 与宽度一致：INT64 解析 + 下限 1、上限 INT_MAX 的范围校验 */
    if (ret < 0)  /* 解析失败分支 */
        return ret;  /* 直接返回错误码，中止参数解析 */

    screen_height = num;  /* 写入全局 screen_height，后续 create_window() 用它创建 SDL 窗口 */
    return 0;  /* 成功返回 0 */
}

/* ----------------------------------------------------------------------
 * opt_format —— 强制指定输入容器格式（对应选项 -f）
 * 例如 "ffplay -f sdp xxx"、"ffplay -f lavfi testsrc"。
 * 用名字在 libavformat 注册表里查 AVInputFormat，查不到即致命错误。
 * 结果 file_iformat 会作为 avformat_open_input() 的 format 参数，
 * 从而绕过按扩展名/探测自动选择 demuxer 的流程。
 * ---------------------------------------------------------------------- */
static int opt_format(void *optctx, const char *opt, const char *arg)  /* 选项 -f 的回调：强制指定输入格式（demuxer） */
{
    file_iformat = av_find_input_format(arg);  /* 按名称在 libavformat 中查找输入格式，结果存入全局 file_iformat */
    if (!file_iformat) {  /* 查找失败（格式名拼错或该 demuxer 未编译进来） */
        av_log(NULL, AV_LOG_FATAL, "Unknown input format: %s\n", arg);  /* 输出致命级日志告知未知输入格式 */
        return AVERROR(EINVAL);  /* 返回参数无效错误 AVERROR(EINVAL) */
    }
    return 0;  /* 格式有效，处理成功 */
}

/* ----------------------------------------------------------------------
 * opt_sync —— 音视频同步主时钟选择（对应选项 -sync，见 3776 行）
 * 三种取值：
 *   audio —— AV_SYNC_AUDIO_MASTER，以音频时钟为基准，视频去追音频，
 *            这是 ffplay 的默认行为（人耳对音频卡顿最敏感）；
 *   video —— AV_SYNC_VIDEO_MASTER，以视频时钟为基准，音频延迟/丢帧去
 *            匹配视频；
 *   ext   —— AV_SYNC_EXTERNAL_CLOCK，使用外部系统时钟，音视频都向外部
 *            时钟看齐，适合直播/与外部时间对齐的场景。
 * 非法取值直接 exit(1) 终止进程（这里没有走错误码返回路径）。
 * ---------------------------------------------------------------------- */
static int opt_sync(void *optctx, const char *opt, const char *arg)  /* 选项 -sync 的回调：选择主时钟类型 */
{
    if (!strcmp(arg, "audio"))  /* 参数为 audio：以音频为主时钟 */
        av_sync_type = AV_SYNC_AUDIO_MASTER;  /* 写入全局 av_sync_type = AV_SYNC_AUDIO_MASTER（ffplay 默认） */
    else if (!strcmp(arg, "video"))  /* 参数为 video：以视频为主时钟 */
        av_sync_type = AV_SYNC_VIDEO_MASTER;  /* 写入 av_sync_type = AV_SYNC_VIDEO_MASTER */
    else if (!strcmp(arg, "ext"))  /* 参数为 ext：使用外部时钟 */
        av_sync_type = AV_SYNC_EXTERNAL_CLOCK;  /* 写入 av_sync_type = AV_SYNC_EXTERNAL_CLOCK */
    else {  /* 其余任意取值均视为非法 */
        av_log(NULL, AV_LOG_ERROR, "Unknown value for %s: %s\n", opt, arg);  /* 打印错误日志，指出是哪个选项的取值不认识 */
        exit(1);  /* 这里不经错误码而直接结束进程（exit(1)） */
    }
    return 0;  /* 合法取值处理完毕 */
}

/* ----------------------------------------------------------------------
 * opt_show_mode —— 波形/频谱显示模式（对应选项 -showmode，见 3789 行）
 * 先按字符串匹配："video" / "waves" / "rdft"；
 * 若都不是，则 fall back 到把参数当作整数（0 .. SHOW_MODE_NB-1）解析，
 * 于是 "-showmode 0" 与 "-showmode video" 等价。
 * 该取值最终决定 audio_display() 里画声音波形还是 RDFT 频谱。
 * ---------------------------------------------------------------------- */
static int opt_show_mode(void *optctx, const char *opt, const char *arg)  /* 选项 -showmode 的回调：选择音频可视化显示方式 */
{
    show_mode = !strcmp(arg, "video") ? SHOW_MODE_VIDEO :  /* 字符串 video -> SHOW_MODE_VIDEO（正常显示视频，不画波形） */
                !strcmp(arg, "waves") ? SHOW_MODE_WAVES :  /* 字符串 waves -> SHOW_MODE_WAVES（绘制音频波形） */
                !strcmp(arg, "rdft" ) ? SHOW_MODE_RDFT  : SHOW_MODE_NONE;  /* 字符串 rdft -> SHOW_MODE_RDFT（绘制 RDFT 频谱）；都不匹配先记为 SHOW_MODE_NONE */

    if (show_mode == SHOW_MODE_NONE) {  /* 没匹配到字符串时，尝试把参数当作模式编号（数字写法）解析 */
        double num;  /* 承接数字结果的临时变量 */
        int ret = parse_number(opt, arg, OPT_TYPE_INT, 0, SHOW_MODE_NB-1, &num);  /* 按 OPT_TYPE_INT 解析，合法范围 0 ~ SHOW_MODE_NB-1 */
        if (ret < 0)  /* 数字也不合法（非数字或越界） */
            return ret;  /* 向框架返回错误码 */
        show_mode = num;  /* 采用数字形式指定的显示模式（double 截断为枚举值） */
    }
    return 0;  /* 显示模式设置成功 */
}

/* ----------------------------------------------------------------------
 * opt_input_file —— 记录输入文件名
 * 命令行中未被 -选项 消耗的裸参数（即真正要播放的文件名）会被框架作为
 * 名为 "-" 的伪选项交给这个回调处理。
 * 特例："-" 表示从标准输入读取，改写成 ffmpeg 协议写法 "fd:"。
 * 只允许出现一次输入文件，重复指定将报致命错误。
 * 注意函数签名只有 (void*, const char *filename)，第二个参数即文件名。
 * ---------------------------------------------------------------------- */
static int opt_input_file(void *optctx, const char *filename)  /* 裸参数（输入文件名）的处理回调，由伪选项 “-” 触发 */
{
    if (input_filename) {  /* 已经记录过一次输入文件，说明命令行给了多个文件 */
        av_log(NULL, AV_LOG_FATAL,  /* 致命级日志：ffplay 只支持一个输入文件 */
               "Argument '%s' provided as input filename, but '%s' was already specified.\n",  /* 日志正文：新文件名与前一个文件名一并打印，便于定位误输入 */
                filename, input_filename);  /* 日志实参：本次的文件名与先前已接受的文件名 */
        return AVERROR(EINVAL);  /* 返回参数无效错误，不再覆盖已有输入名 */
    }
    if (!strcmp(filename, "-"))  /* 命令行用 “-” 表示从标准输入读取 */
        filename = "fd:";  /* 翻译成 ffmpeg 的文件描述符协议前缀 “fd:” */
    input_filename = av_strdup(filename);  /* 复制一份文件名保存（生命周期需长于 argv） */
    if (!input_filename)  /* av_strdup 返回 NULL 说明内存分配失败 */
        return AVERROR(ENOMEM);  /* 返回内存不足错误码 */

    return 0;  /* 输入文件名记录成功 */
}

/* ----------------------------------------------------------------------
 * opt_codec —— 强制指定解码器（对应 -c / -codec 及其带流类型后缀的写法）
 * 用法：-c:v libav1 / -c:a fdkAAC / -c:s webvtt
 * 实现方式：在选项名字符串里找冒号 ':'，取冒号后的第一个字符判断媒体类型，
 *   'v' -> video_codec_name，'a' -> audio_codec_name，'s' -> subtitle_codec_name。
 * 这三个全局变量随后在 stream_component_open() 里用 avcodec_find_decoder_by_name()
 * 查找指定解码器，找不到则回退到默认解码器。
 * 若写成不带冒号的 "-codec xxx"，则因为没有媒体说明符而报错。
 * ---------------------------------------------------------------------- */
static int opt_codec(void *optctx, const char *opt, const char *arg)  /* 选项 -c / -codec 的回调：按流类型强制指定解码器 */
{
   const char *spec = strchr(opt, ':');  /* 在选项名中查找冒号，如 “-c:v” 中指向 ':'；找不到则为 NULL */
   const char **name;  /* 指向目标全局指针（audio/subtitle/video_codec_name）的二级指针 */
   if (!spec) {  /* 选项名里没有 ':'，即缺少媒体类型说明符 */
       av_log(NULL, AV_LOG_ERROR,  /* 打印错误日志（跨三行的调用开始） */
              "No media specifier was specified in '%s' in option '%s'\n",  /* 日志正文：说明该选项缺少 media specifier */
               arg, opt);  /* 日志实参：解码器名与选项名 */
       return AVERROR(EINVAL);  /* 返回参数无效错误 */
   }
   spec++;  /* 跳过冒号，spec 指向媒体类型字母（v/a/s） */

   switch (spec[0]) {  /* 按媒体类型字母分派到对应的全局变量 */
   case 'a' : name = &audio_codec_name;    break;  /* 'a'：音频解码器名，绑定 audio_codec_name */
   case 's' : name = &subtitle_codec_name; break;  /* 's'：字幕解码器名，绑定 subtitle_codec_name */
   case 'v' : name = &video_codec_name;    break;  /* 'v'：视频解码器名，绑定 video_codec_name */
   default:  /* 其他字母（如 -c:d）ffplay 不支持 */
       av_log(NULL, AV_LOG_ERROR,  /* 错误日志输出（多行调用的起始行） */
              "Invalid media specifier '%s' in option '%s'\n", spec, opt);  /* 日志正文与实参：非法媒体说明符 */
       return AVERROR(EINVAL);  /* 返回参数无效错误 */
   }

   av_freep(name);  /* 释放该变量原先保存的字符串（若为 NULL 则安全无操作） */
   *name = av_strdup(arg);  /* 复制用户给的解码器名字符串 */
   return *name ? 0 : AVERROR(ENOMEM);  /* 复制成功返回 0，失败返回 AVERROR(ENOMEM) */
}

/* ----------------------------------------------------------------------
 * dummy —— 占位变量
 * OptionDef 的 u.dst_ptr / u.off 必须指向一个真实对象，而 "-i" 这个选项
 * 在 ffplay 中并没有实际用途（真正的输入文件走裸参数路径），因此这里提供
 * 一个可写但从不读取的 int 供其绑定，避免把 NULL 放进选项表。
 * 声明它同时还能顺带消除"静态函数/变量未使用"之类的编译告警场景。
 * ---------------------------------------------------------------------- */
static int dummy;  /* 供 “-i” 选项绑定的占位 int，值本身从不使用 */

/* ======================================================================
 *                          options[] 命令行选项总表
 * ----------------------------------------------------------------------
 * 每一项是一个 OptionDef 结构（定义见 fftools/cmdutils.h），按位置依次为：
 *   { 选项名, 类型 type, 标志位 flags, { 值存放位置 u }, 帮助文本 help, 参数名 argname }
 * 只有前 4 项必填，help/argname 省略时帮助里相应留空。
 *
 * 一、类型（enum OptionType，本版本用 OPT_TYPE_* 前缀）：
 *   OPT_TYPE_FUNC   —— 由 u.func_arg 回调自行处理参数；只有配合 OPT_FUNC_ARG
 *                      时框架才会把 arg 传进去，否则视为无参选项。
 *   OPT_TYPE_BOOL   —— 开关型，不需要参数，出现即把 u.dst_ptr 指向的 int 置 1。
 *   OPT_TYPE_STRING —— 复制参数字符串（strdup）到 u.dst_ptr 指向的 char* 变量。
 *   OPT_TYPE_INT / OPT_TYPE_INT64 / OPT_TYPE_FLOAT / OPT_TYPE_DOUBLE
 *                   —— 按对应数值类型解析参数后写入 u.dst_ptr 指向的变量。
 *   OPT_TYPE_TIME   —— 时间表达式，支持 "10"、"00:01:30.5" 等写法，解析为秒。
 *
 * 二、标志位（flags，按位或组合）：
 *   OPT_FUNC_ARG (1<<0) —— 声明该 FUNC 选项需要参数，框架会把 arg 传给回调；
 *                          只能与 OPT_TYPE_FUNC 搭配，否则是断言错误。
 *   OPT_EXIT     (1<<1) —— 处理完该选项后立即退出（如 -h / -version / -codecs）。
 *   OPT_EXPERT   (1<<2) —— 专家/高级选项，只影响 -h 输出的分组：
 *                          show_help_default() 用 "Main options"(无 OPT_EXPERT)
 *                          与 "Advanced options"(有 OPT_EXPERT) 分开展示。
 *   OPT_VIDEO / OPT_AUDIO / OPT_SUBTITLE / OPT_DATA (1<<3..1<<6)
 *                          —— 标记选项适用的媒体类型，用于帮助分组与流相关过滤。
 *   OPT_PERFILE  (1<<7) —— 该选项是"逐文件"选项（ffmpeg 多输入/多输出场景用）。
 *   OPT_OFFSET   = OPT_FLAG_OFFSET(1<<8) | OPT_PERFILE
 *                          —— 表示 u.off 不是绝对地址，而是相对于某个
 *                             输入/输出上下文结构体首地址的字节偏移，
 *                             即"每个输入/输出文件各存一份该值"，通常配合
 *                             offsetof() 使用。ffplay 只有单个播放对象，
 *                             所以本表里没有任何条目使用 OPT_OFFSET。
 *   OPT_SPEC / OPT_PERSTREAM —— 选项可带"流说明符"（如 -b:v 4M），解析成
 *                             SpecifierOptList 数组；同样是 ffmpeg 专用。
 *   OPT_INPUT (1<<11) / OPT_OUTPUT (1<<12) —— 指明逐文件选项作用于输入还是输出侧。
 *
 * 三、与旧版 ffmpeg 宏名的对应关系（很多资料里看到的是旧名字）：
 *   旧 HAS_ARG            -> 本版本取消：除 OPT_TYPE_BOOL 外各类型默认带参数，
 *                            FUNC 型改为显式写 OPT_FUNC_ARG；
 *   旧 PTYPE_INT/FLAGS/SAMPLE_FMT/CHLAYOUT/RATIONAL/STRING/VIDEO_RATE
 *                         -> 本版本统一为 OPT_TYPE_INT / OPT_TYPE_BOOL /
 *                            OPT_TYPE_STRING / OPT_TYPE_FLOAT / OPT_TYPE_TIME 等；
 *                            SAMPLE_FMT、CHLAYOUT、VIDEO_RATE、RATIONAL 这些
 *                            专用解析类型已合并进 AVOption 体系，ffplay 不再需要；
 *   旧 OPT_OFFSET         -> 语义保留（仍是"结构体偏移 + 逐文件"），见上文；
 *   旧 .func_arg / OPT_EXPERT / OPT_INPUT -> 名字与语义未变，本表仍在用。
 *
 * 四、阅读本表的方法：下面每一行 = 一个命令行开关，行尾注释逐条写明
 *    "选项名 / 参数含义 / 绑定的全局变量或回调函数"。
 * ====================================================================== */
static const OptionDef options[] = {  /* ffplay 全部命令行选项的定义表，parse_options() 与 show_help_options() 都读它 */
    CMDUTILS_COMMON_OPTIONS  /* 宏展开：注入 -L/-h/-version/-formats/-codecs/-loglevel/-hide_banner 等所有 fftool 通用选项（该宏内部各行以反斜杠续行） */
    { "x",                  OPT_TYPE_FUNC, OPT_FUNC_ARG, { .func_arg = opt_width }, "force displayed width", "width" },  /* -x <width>：强制窗口显示宽度；FUNC 型带参数，回调 opt_width */
    { "y",                  OPT_TYPE_FUNC, OPT_FUNC_ARG, { .func_arg = opt_height }, "force displayed height", "height" },  /* -y <height>：强制窗口显示高度；FUNC 型带参数，回调 opt_height */
    { "fs",                 OPT_TYPE_BOOL,            0, { &is_full_screen }, "force full screen" },  /* -fs：全屏播放，出现即把全局 is_full_screen 置 1（BOOL 无需参数） */
    { "an",                 OPT_TYPE_BOOL,            0, { &audio_disable }, "disable audio" },  /* -an：不播放音频，置 audio_disable=1（不创建音频流/解码线程） */
    { "vn",                 OPT_TYPE_BOOL,            0, { &video_disable }, "disable video" },  /* -vn：不播放视频，置 video_disable=1 */
    { "sn",                 OPT_TYPE_BOOL,            0, { &subtitle_disable }, "disable subtitling" },  /* -sn：不处理字幕，置 subtitle_disable=1 */
    { "ast",                OPT_TYPE_STRING, OPT_EXPERT, { &wanted_stream_spec[AVMEDIA_TYPE_AUDIO] }, "select desired audio stream", "stream_specifier" },  /* -ast <stream_specifier>：用流说明符挑选想播的音频流，写入 wanted_stream_spec[AVMEDIA_TYPE_AUDIO]；专家选项 */
    { "vst",                OPT_TYPE_STRING, OPT_EXPERT, { &wanted_stream_spec[AVMEDIA_TYPE_VIDEO] }, "select desired video stream", "stream_specifier" },  /* -vst <stream_specifier>：挑选视频流，写入 wanted_stream_spec[AVMEDIA_TYPE_VIDEO]；专家选项 */
    { "sst",                OPT_TYPE_STRING, OPT_EXPERT, { &wanted_stream_spec[AVMEDIA_TYPE_SUBTITLE] }, "select desired subtitle stream", "stream_specifier" },  /* -sst <stream_specifier>：挑选字幕流，写入 wanted_stream_spec[AVMEDIA_TYPE_SUBTITLE]；专家选项 */
    { "ss",                 OPT_TYPE_TIME,            0, { &start_time }, "seek to a given position in seconds", "pos" },  /* -ss <pos>：起始播放位置（单位秒，支持时间表达式），OPT_TYPE_TIME 写入全局 start_time */
    { "t",                  OPT_TYPE_TIME,            0, { &duration }, "play  \"duration\" seconds of audio/video", "duration" },  /* -t <duration>：只播放指定时长的音视频（秒），写入全局 duration */
    { "bytes",              OPT_TYPE_INT,             0, { &seek_by_bytes }, "seek by bytes 0=off 1=on -1=auto", "val" },  /* -bytes <val>：以字节为单位 seek，0 关闭/1 开启/-1 自动，写入 seek_by_bytes */
    { "seek_interval",      OPT_TYPE_FLOAT,           0, { &seek_interval }, "set seek interval for left/right keys, in seconds", "seconds" },  /* -seek_interval <seconds>：左右方向键每次快进/快退的秒数，FLOAT 写入 seek_interval */
    { "nodisp",             OPT_TYPE_BOOL,            0, { &display_disable }, "disable graphical display" },  /* -nodisp：关闭图形显示（纯音频播放），置 display_disable=1 */
    { "noborder",           OPT_TYPE_BOOL,            0, { &borderless }, "borderless window" },  /* -noborder：无边框窗口，置 borderless=1 */
    { "alwaysontop",        OPT_TYPE_BOOL,            0, { &alwaysontop }, "window always on top" },  /* -alwaysontop：窗口总在最前，置 alwaysontop=1 */
    { "volume",             OPT_TYPE_INT,             0, { &startup_volume}, "set startup volume 0=min 100=max", "volume" },  /* -volume <volume>：启动音量 0=最小 100=最大，INT 写入 startup_volume */
    { "f",                  OPT_TYPE_FUNC, OPT_FUNC_ARG, { .func_arg = opt_format }, "force format", "fmt" },  /* -f <fmt>：强制输入格式；FUNC 型带参数，回调 opt_format */
    { "stats",              OPT_TYPE_BOOL,   OPT_EXPERT, { &show_status }, "show status", "" },  /* -stats：持续刷新显示帧率/缓冲等统计信息，置 show_status=1；专家选项 */
    { "fast",               OPT_TYPE_BOOL,   OPT_EXPERT, { &fast }, "non spec compliant optimizations", "" },  /* -fast：允许不完全符合规范的加速优化，置 fast=1；专家选项 */
    { "genpts",             OPT_TYPE_BOOL,   OPT_EXPERT, { &genpts }, "generate pts", "" },  /* -genpts：生成缺失的 PTS，置 genpts=1；专家选项 */
    { "drp",                OPT_TYPE_INT,    OPT_EXPERT, { &decoder_reorder_pts }, "let decoder reorder pts 0=off 1=on -1=auto", ""},  /* -drp <0/1/-1>：是否让解码器重排 PTS（decoder reorder pts），写入 decoder_reorder_pts；专家选项 */
    { "lowres",             OPT_TYPE_INT,    OPT_EXPERT, { &lowres }, "", "" },  /* -lowres <n>：低分辨率解码档位（1/2、1/4 …），写入 lowres；专家选项，无帮助文本 */
    { "sync",               OPT_TYPE_FUNC, OPT_FUNC_ARG | OPT_EXPERT, { .func_arg = opt_sync }, "set audio-video sync. type (type=audio/video/ext)", "type" },  /* -sync <type>：同步方式 audio/video/ext；FUNC 型带参数 + 专家，回调 opt_sync */
    { "autoexit",           OPT_TYPE_BOOL,   OPT_EXPERT, { &autoexit }, "exit at the end", "" },  /* -autoexit：播放结束自动退出程序，置 autoexit=1；专家选项 */
    { "exitonkeydown",      OPT_TYPE_BOOL,   OPT_EXPERT, { &exit_on_keydown }, "exit on key down", "" },  /* -exitonkeydown：任意按键按下即退出，置 exit_on_keydown=1；专家选项 */
    { "exitonmousedown",    OPT_TYPE_BOOL,   OPT_EXPERT, { &exit_on_mousedown }, "exit on mouse down", "" },  /* -exitonmousedown：鼠标按下即退出，置 exit_on_mousedown=1；专家选项 */
    { "loop",               OPT_TYPE_INT,    OPT_EXPERT, { &loop }, "set number of times the playback shall be looped", "loop count" },  /* -loop <loop count>：循环播放次数，写入 loop；专家选项 */
    { "framedrop",          OPT_TYPE_BOOL,   OPT_EXPERT, { &framedrop }, "drop frames when cpu is too slow", "" },  /* -framedrop：CPU 太慢时丢弃视频帧以保音频连续，置 framedrop=1；专家选项 */
    { "infbuf",             OPT_TYPE_BOOL,   OPT_EXPERT, { &infinite_buffer }, "don't limit the input buffer size (useful with realtime streams)", "" },  /* -infbuf：不限制输入缓冲上限，适合实时流，置 infinite_buffer=1；专家选项 */
    { "window_title",       OPT_TYPE_STRING,          0, { &window_title }, "set window title", "window title" },  /* -window_title <window title>：设置窗口标题字符串，写入 window_title */
    { "left",               OPT_TYPE_INT,    OPT_EXPERT, { &screen_left }, "set the x position for the left of the window", "x pos" },  /* -left <x pos>：窗口左边界 x 坐标，INT 写入 screen_left；专家选项 */
    { "top",                OPT_TYPE_INT,    OPT_EXPERT, { &screen_top }, "set the y position for the top of the window", "y pos" },  /* -top <y pos>：窗口上边界 y 坐标，INT 写入 screen_top；专家选项 */
    { "vf",                 OPT_TYPE_FUNC, OPT_FUNC_ARG | OPT_EXPERT, { .func_arg = opt_add_vfilter }, "set video filters", "filter_graph" },  /* -vf <filter_graph>：视频滤镜图；FUNC 型带参数 + 专家，回调 opt_add_vfilter（追加到全局 vfilters 串） */
    { "af",                 OPT_TYPE_STRING,          0, { &afilters }, "set audio filters", "filter_graph" },  /* -af <filter_graph>：音频滤镜图字符串，写入 afilters，随后传给 audio 滤镜上下文 */
    { "rdftspeed",          OPT_TYPE_INT, OPT_AUDIO | OPT_EXPERT, { &rdftspeed }, "rdft speed", "msecs" },  /* -rdftspeed <msecs>：频谱刷新速度（毫秒），带 OPT_AUDIO 媒体类型标记；专家选项 */
    { "showmode",           OPT_TYPE_FUNC, OPT_FUNC_ARG, { .func_arg = opt_show_mode}, "select show mode (0 = video, 1 = waves, 2 = RDFT)", "mode" },  /* -showmode <mode>：选择显示模式 0=video/1=waves/2=RDFT；FUNC 型带参数，回调 opt_show_mode */
    { "i",                  OPT_TYPE_BOOL,            0, { &dummy}, "read specified file", "input_file"},  /* -i：BOOL 型开关，仅绑定占位变量 dummy；ffplay 的输入文件实际由裸参数路径处理，此选项只为兼容 ffmpeg 习惯而存在 */
    { "codec",              OPT_TYPE_FUNC, OPT_FUNC_ARG, { .func_arg = opt_codec}, "force decoder", "decoder_name" },  /* -codec[:spec] <decoder_name>：强制解码器；FUNC 型带参数，回调 opt_codec */
    { "acodec",             OPT_TYPE_STRING, OPT_EXPERT, {    &audio_codec_name }, "force audio decoder",    "decoder_name" },  /* -acodec <decoder_name>：强制音频解码器，字符串写入 audio_codec_name；专家选项 */
    { "scodec",             OPT_TYPE_STRING, OPT_EXPERT, { &subtitle_codec_name }, "force subtitle decoder", "decoder_name" },  /* -scodec <decoder_name>：强制字幕解码器，字符串写入 subtitle_codec_name；专家选项 */
    { "vcodec",             OPT_TYPE_STRING, OPT_EXPERT, {    &video_codec_name }, "force video decoder",    "decoder_name" },  /* -vcodec <decoder_name>：强制视频解码器，字符串写入 video_codec_name；专家选项 */
    { "autorotate",         OPT_TYPE_BOOL,            0, { &autorotate }, "automatically rotate video", "" },  /* -autorotate：按容器元数据自动旋转视频，置 autorotate=1（默认开启） */
    { "find_stream_info",   OPT_TYPE_BOOL, OPT_INPUT | OPT_EXPERT, { &find_stream_info },  /* -find_stream_info：是否执行探测以补全流信息，绑定 find_stream_info；带 OPT_INPUT 标记、专家选项（帮助文本在下一行） */
        "read and decode the streams to fill missing information with heuristics" },  /* （上一行选项的帮助文本）读取并解码各流，用启发式方法填补缺失信息 */
    { "filter_threads",     OPT_TYPE_INT,    OPT_EXPERT, { &filter_nbthreads }, "number of filter threads per graph" },  /* -filter_threads <n>：每个滤镜图可用的线程数，INT 写入 filter_nbthreads；专家选项 */
    { "enable_vulkan",      OPT_TYPE_BOOL,            0, { &enable_vulkan }, "enable vulkan renderer" },  /* -enable_vulkan：启用 Vulkan 渲染后端，置 enable_vulkan=1 */
    { "vulkan_params",      OPT_TYPE_STRING, OPT_EXPERT, { &vulkan_params }, "vulkan configuration using a list of key=value pairs separated by ':'" },  /* -vulkan_params <k=v:k=v>：以冒号分隔的键值对配置 Vulkan 渲染器，写入 vulkan_params；专家选项 */
    { "video_bg",           OPT_TYPE_STRING, OPT_EXPERT, { &video_background }, "set video background for transparent videos" },  /* -video_bg <颜色>：为带透明通道的视频指定背景色，写入 video_background；专家选项 */
    { "hwaccel",            OPT_TYPE_STRING, OPT_EXPERT, { &hwaccel }, "use HW accelerated decoding" },  /* -hwaccel <名称>：使用硬件加速解码（如 vulkan/d3d11va），写入 hwaccel；专家选项 */
    { NULL, },  /* 终止哨兵：名为 NULL 的空条目，标志选项表结束 */
};

/*
 * ==========================================================================
 * 段落十七（ffplay.c 文件末段，源文件第 3806 行 ~ 第 3983 行）
 * 内容：show_usage（简要用法） + show_help_default（完整帮助文本）
 *       + main（ffplay 进程入口，负责初始化、打开流、进入事件循环）
 * 说明：本文件为纯注释版本，代码语句与源文件逐字一致，未做任何逻辑改动。
 * ==========================================================================
 */

/*
 * show_usage —— 打印"一行式"简要用法提示。
 *
 * 作用：向日志系统输出三行最精简的用法说明（程序定位 + 调用格式 + 空行），
 *       供 -h 帮助流程以及参数缺失时的错误提示复用。
 * 参数：无（void）。要输出的程序名通过文件级全局变量 program_name 取得。
 * 返回值：无（void）。
 * 输出目标：走 av_log 而非 printf，因此输出级别/回调受 av_log_set_level 与
 *       av_log_set_callback 控制；此处使用 AV_LOG_INFO，属于默认可见级别。
 * 调用时机：本文件内由 show_help_default 和 main 的"未指定输入文件"分支调用。
 */
static void show_usage(void)
{
    av_log(NULL, AV_LOG_INFO, "Simple media player\n");  /* 输出一句话程序简介 */
    av_log(NULL, AV_LOG_INFO, "usage: %s [options] input_file\n", program_name);  /* 打印调用格式，%s 展开为程序名 */
    av_log(NULL, AV_LOG_INFO, "\n");  /* 输出空行，与后续帮助正文分隔 */
}

/*
 * show_help_default —— 打印 ffplay 的完整帮助文本（对应命令行 -h / -help）。
 *
 * 作用：本函数是选项表中 "-h" 选项绑定的帮助回调（原型符合
 *       AVOption 风格的 void (*)(const char *opt, const char *arg) 签名）。
 *       它按"用法 -> 主选项 -> 高级选项 -> 各库私有选项 -> 播放期快捷键"
 *       的顺序，把全部帮助信息一次性打印出来。
 * 参数：opt  触发本回调的选项名（通常为标准输入 "h"）；
 *       arg  该选项携带的参数值。二者在本实现中均不使用，仅为满足回调签名。
 * 返回值：无（void）。
 * 输出顺序与含义：
 *   1) av_log_set_callback(log_callback_help)：把 libav* 各库的日志重定向到
 *      帮助专用回调，使库内部打印的选项说明与 ffplay 自身的输出格式统一；
 *   2) show_usage()：先给出最简用法；
 *   3) show_help_options(options, "Main options:", 0, OPT_EXPERT)：打印
 *      flags 中"未置 OPT_EXPERT"的选项，即常用主选项；
 *   4) show_help_options(options, "Advanced options:", OPT_EXPERT, 0)：打印
 *      flags 中"已置 OPT_EXPERT"的选项，即专家/高级选项（掩码与省略掩码互换）；
 *   5) show_help_children(...)：递归打印 avcodec/avformat/avfilter 三个
 *      AVClass 下的私有选项，分别以解码参数与滤镜参数标志过滤；
 *   6) 最后的 printf：打印播放期间可用的键盘/鼠标快捷键对照表。
 * 注意：帮助文本打印完毕后，调用方（选项解析流程）会以 AVERROR_EXIT 结束
 *       进程，因此 ffplay -h 不会真正开始播放。
 */
void show_help_default(const char *opt, const char *arg)
{
    av_log_set_callback(log_callback_help);  /* 切换日志回调为帮助输出专用版本，统一格式 */
    show_usage();  /* 先打印一行式简要用法 */
    show_help_options(options, "Main options:", 0, OPT_EXPERT);  /* 打印常用主选项（排除 OPT_EXPERT 标志项） */
    show_help_options(options, "Advanced options:", OPT_EXPERT, 0);  /* 打印专家/高级选项（仅含 OPT_EXPERT 标志项） */
    printf("\n");  /* 分组之间插入空行 */
    show_help_children(avcodec_get_class(), AV_OPT_FLAG_DECODING_PARAM);  /* 递归打印解码器/编解码库私有选项 */
    show_help_children(avformat_get_class(), AV_OPT_FLAG_DECODING_PARAM);  /* 递归打印解封装器/格式库私有选项 */
    show_help_children(avfilter_get_class(), AV_OPT_FLAG_FILTERING_PARAM);  /* 递归打印滤镜库私有选项 */
    /*
     * 下面这一整条 printf 是"单个字符串字面量"由多行相邻字符串常量拼接而成，
     * 从下一行直到行尾的 ) ; 之前都处于字符串续写状态，
     * 因此这些行内绝对不可插入任何注释。
     * 内容即播放期间的快捷键对照表：退出、全屏、暂停、静音、音量、
     * 音/视/字幕轨切换、逐帧、 +/- 跳转（秒/分/章）、鼠标点击跳转与双击全屏。
     */
    printf("\nWhile playing:\n"
           "q, ESC              quit\n"
           "f                   toggle full screen\n"
           "p, SPC              pause\n"
           "m                   toggle mute\n"
           "9, 0                decrease and increase volume respectively\n"
           "/, *                decrease and increase volume respectively\n"
           "a                   cycle audio channel in the current program\n"
           "v                   cycle video channel\n"
           "t                   cycle subtitle channel in the current program\n"
           "c                   cycle program\n"
           "w                   cycle video filters or show modes\n"
           "s                   activate frame-step mode\n"
           "left/right          seek backward/forward by 10 seconds or a custom interval if -seek_interval is set\n"
           "down/up             seek backward/forward 1 minute\n"
           "page down/page up   seek to previous/next chapter or backward/forward 10 minutes if no chapters\n"
           "right mouse click   seek to percentage in file corresponding to fraction of width\n"
           "left double-click   toggle full screen\n"
           );  /* 字符串结束并结束该 printf 语句，输出快捷键说明 */
}

/* Called from the main */
/*
 * main —— ffplay 进程入口，整个播放器的总装配线。
 *
 * 参数：argc/argv 标准命令行参数计数与数组。
 * 返回值：int。实际上正常路径不会执行到 return：event_loop 内部一旦播放结束
 *         便调用 do_exit 直接终止进程；这里的 return 0 仅是语法上的兜底。
 *
 * 整体执行顺序（四个阶段）：
 *   阶段一 初始化：动态库加载环境 -> 日志策略 -> 组件注册（设备/网络）
 *                   -> 信号处理 -> 打印 banner -> 解析命令行选项 -> 校验输入文件
 *                   -> 按开关裁剪并初始化 SDL 子系统 -> 屏蔽无用事件
 *                   -> 创建窗口与渲染器（Vulkan 或 SDL 软件/硬件渲染器）
 *   阶段二 打开流：stream_open 创建 VideoState，内部完成探测、打开解码器、
 *                   启动 read/decode/显示/音频 等线程并开始播放
 *   阶段三 事件循环：event_loop 处理 SDL 事件与音频关闭信号，直到播放结束
 *   阶段四 清理：由 do_exit 统一执行（关闭设备、SDL_Quit、exit），
 *                   因此 main 尾部不会返回到普通 C 运行时清理路径
 *
 * 退出码语义：
 *   exit(0) —— 用户属"正常请求退出"（如 -h 打印帮助后返回 AVERROR_EXIT）；
 *   exit(1) —— 选项解析失败、未指定输入文件、SDL 初始化失败等错误路径；
 *   do_exit(NULL) —— 运行期致命错误（窗口/渲染器/VideoState 创建失败）；
 *   sigterm_handler —— 收到 SIGINT/SIGTERM 后置全局退出标志并由 do_exit 收尾。
 */
int main(int argc, char **argv)
{
    int flags, ret;  /* flags 暂存 SDL_Init 所需子系统标志位；ret 承接各步骤返回码 */
    VideoState *is;  /* 播放器核心状态结构指针，由 stream_open 分配并填充 */

    /* ---------- 阶段 1.1：运行环境与日志策略 ---------- */
    init_dynload();  /* 准备动态加载环境（Windows 下调整 DLL 搜索路径），供外部编解码库加载 */

    av_log_set_flags(AV_LOG_SKIP_REPEATED);  /* 重复日志只打印一次，避免刷屏 */
    parse_loglevel(argc, argv, options);  /* 预扫描 -loglevel/-v 等参数，提前设定日志级别 */

    /* register all codecs, demux and protocols */
    /* ---------- 阶段 1.2：注册组件并初始化网络子系统 ---------- */
#if CONFIG_AVDEVICE /* 仅当构建时启用 libavdevice 配置项时才编译设备注册代码 */
    avdevice_register_all();  /* 注册全部输入/输出设备（如 dshow、v4l2、alsa） */
#endif /* CONFIG_AVDEVICE */
    avformat_network_init();  /* 初始化网络协议栈（Windows 上完成 WSAStartup 等） */

    signal(SIGINT , sigterm_handler); /* Interrupt (ANSI).    */  /* 捕获 Ctrl+C，转入统一退出处理 */
    signal(SIGTERM, sigterm_handler); /* Termination (ANSI).  */  /* 捕获 kill 终止信号，转入统一退出处理 */

    show_banner(argc, argv, options);  /* 打印版本与构建信息 banner（会顺带处理 -version/-builders） */

    /* ---------- 阶段 1.3：解析命令行选项（内部会 parse_optgroup 并注册帮助选项） ---------- */
    ret = parse_options(NULL, argc, argv, options, opt_input_file);  /* 解析全部选项；位置参数交给 opt_input_file 记录输入文件 */
    if (ret < 0)  /* 解析阶段返回负值：要么用户要求退出，要么参数非法 */
        exit(ret == AVERROR_EXIT ? 0 : 1);  /* AVERROR_EXIT（如 -h）算正常退出返回 0，其余错误返回 1 */

    /* ---------- 阶段 1.4：输入文件合法性校验 ---------- */
    if (!input_filename) {  /* 未提供任何输入文件路径 */
        show_usage();  /* 先打印简要用法 */
        av_log(NULL, AV_LOG_FATAL, "An input file must be specified\n");  /* 致命错误：必须指定输入文件 */
        av_log(NULL, AV_LOG_FATAL,
               "Use -h to get full help or, even better, run 'man %s'\n", program_name);  /* 提示用 -h 或 man 手册获取完整帮助 */
        exit(1);  /* 参数缺失，以失败码 1 终止进程 */
    }

    /* ---------- 阶段 1.5：按需裁剪并初始化 SDL 子系统 ---------- */
    if (display_disable) {  /* -nodisp：完全不显示视频，故连带关闭视频子系统 */
        video_disable = 1;  /* 同步置位"禁用视频"，后续解码/显示环节都会跳过 */
    }
    flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER;  /* 默认需要视频、音频、定时器三个子系统 */
    if (audio_disable)  /* -anovideo/-novideo 之外的 -an：不要音频 */
        flags &= ~SDL_INIT_AUDIO;  /* 从标志位中清除音频子系统 */
    else {
        /* Try to work around an occasional ALSA buffer underflow issue when the
         * period size is NPOT due to ALSA resampling by forcing the buffer size. */
        if (!SDL_getenv("SDL_AUDIO_ALSA_SET_BUFFER_SIZE"))  /* 若用户尚未自行设置该环境变量 */
            SDL_setenv("SDL_AUDIO_ALSA_SET_BUFFER_SIZE","1", 1);  /* 强制 ALSA 显式设置缓冲大小，规避非 2 的幂周期导致的欠载 */
    }
    if (display_disable)  /* 无显示模式 */
        flags &= ~SDL_INIT_VIDEO;  /* 从标志位中清除视频子系统 */
    if (SDL_Init (flags)) {  /* 真正初始化 SDL，返回非 0 表示失败 */
        av_log(NULL, AV_LOG_FATAL, "Could not initialize SDL - %s\n", SDL_GetError());  /* 打印 SDL 最后错误串 */
        av_log(NULL, AV_LOG_FATAL, "(Did you set the DISPLAY variable?)\n");  /* 提示常见原因：X11 下未设置 DISPLAY */
        exit(1);  /* SDL 初始化失败，直接以错误码 1 退出 */
    }

    /* ---------- 阶段 1.6：屏蔽播放器不关心的事件类型 ---------- */
    SDL_EventState(SDL_SYSWMEVENT, SDL_IGNORE);  /* 忽略系统窗口消息事件，避免事件队列被噪声填满 */
    SDL_EventState(SDL_USEREVENT, SDL_IGNORE);  /* 忽略通用自定义事件（内部使用的是 SDL_USEREVENT 具体编号，非此通用类型） */

    /* ---------- 阶段 1.7：创建窗口并创建渲染器（Vulkan 优先，否则 SDL 渲染器） ---------- */
    if (!display_disable) {  /* 仅在需要画面显示时才建窗口/渲染器 */
        int flags = SDL_WINDOW_HIDDEN;  /* 局部 flags 遮蔽外层变量：窗口先以隐藏方式创建，避免闪白 */
        if (alwaysontop)  /* -alwaysontop：要求窗口置顶 */
#if SDL_VERSION_ATLEAST(2,0,5) /* 窗口置顶样式需要 SDL 2.0.5 及以后版本 */
            flags |= SDL_WINDOW_ALWAYS_ON_TOP;  /* 追加"始终置顶"窗口样式 */
#else /* 老版本 SDL 无该样式宏 */
            av_log(NULL, AV_LOG_WARNING, "Your SDL version doesn't support SDL_WINDOW_ALWAYS_ON_TOP. Feature will be inactive.\n");  /* 警告置顶功能不可用并降级 */
#endif /* SDL_VERSION_ATLEAST(2,0,5) */
        if (borderless)  /* -borderless：无边框窗口 */
            flags |= SDL_WINDOW_BORDERLESS;  /* 追加无边框样式 */
        else
            flags |= SDL_WINDOW_RESIZABLE;  /* 默认允许用户拖动窗口大小 */

#ifdef SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR /* 该提示仅在 SDL 提供对应宏时可用 */
        SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");  /* 禁止绕过合成器，防止全屏闪烁与 tearing 处理异常 */
#endif /* SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR */
        if (hwaccel && !enable_vulkan) {  /* 指定了硬件加速解码但未启用 Vulkan 显示 */
            av_log(NULL, AV_LOG_INFO, "Enable vulkan renderer to support hwaccel %s\n", hwaccel);  /* 说明为承载硬解帧而自动切到 Vulkan 渲染 */
            enable_vulkan = 1;  /* 强制启用 Vulkan 渲染后端 */
        }
        if (enable_vulkan) {  /* 需要 Vulkan 渲染后端 */
            vk_renderer = vk_get_renderer();  /* 取得全局 Vulkan 渲染器上下文对象 */
            if (vk_renderer) {  /* 上下文创建设备支持 */
#if SDL_VERSION_ATLEAST(2, 0, 6) /* Vulkan 外部窗口表面需要 SDL 2.0.6 的样式宏 */
                flags |= SDL_WINDOW_VULKAN;  /* 声明窗口用于承载 Vulkan 表面 */
#endif /* SDL_VERSION_ATLEAST(2, 0, 6) */
            } else {
                av_log(NULL, AV_LOG_WARNING, "Doesn't support vulkan renderer, fallback to SDL renderer\n");  /* 不支持 Vulkan，回退 SDL 渲染 */
                enable_vulkan = 0;  /* 复位开关，后续走 SDL 渲染器路径 */
            }
        }
        window = SDL_CreateWindow(program_name, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, default_width, default_height, flags);  /* 用标题与默认宽高创建窗口，位置交给系统决定 */
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");  /* 纹理缩放使用线性插值，提升画面质量 */
        if (!window) {  /* 窗口创建失败 */
            av_log(NULL, AV_LOG_FATAL, "Failed to create window: %s", SDL_GetError());  /* 打印 SDL 错误原因 */
            do_exit(NULL);  /* 统一清理路径退出（此时还没有 VideoState 需要释放） */
        }

        if (vk_renderer) {  /* 分支 A：使用 Vulkan 渲染器 */
            AVDictionary *dict = NULL;  /* 存放 vulkan_params 解析出的 key/value 参数表 */

            if (vulkan_params) {  /* 用户通过 -vulkan_params 传入了配置串 */
                int ret = av_dict_parse_string(&dict, vulkan_params, "=", ":", 0);  /* 按 key=value 且以 : 分隔解析为字典 */
                if (ret < 0) {  /* 配置串格式非法 */
                    av_log(NULL, AV_LOG_FATAL, "Failed to parse, %s\n", vulkan_params);  /* 打印无法解析的原始串 */
                    do_exit(NULL);  /* 参数错误，走清理路径退出 */
                }
            }
            ret = vk_renderer_create(vk_renderer, window, dict);  /* 在已创建的窗口上创建 Vulkan 渲染器实例 */
            av_dict_free(&dict);  /* 参数字典已用完，立即释放（NULL 安全） */
            if (ret < 0) {  /* Vulkan 渲染器创建失败 */
                av_log(NULL, AV_LOG_FATAL, "Failed to create vulkan renderer, %s\n", av_err2str(ret));  /* 把错误码转成可读文本后打印 */
                do_exit(NULL);  /* 渲染后端不可用，清理并退出 */
            }
        } else {  /* 分支 B：使用传统 SDL 渲染器 */
            renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);  /* 优先申请硬件加速 + 垂直同步的渲染器，-1 表示自动选驱动 */
            if (!renderer) {  /* 加速渲染器不可用 */
                av_log(NULL, AV_LOG_WARNING, "Failed to initialize a hardware accelerated renderer: %s\n", SDL_GetError());  /* 记录降级警告 */
                renderer = SDL_CreateRenderer(window, -1, 0);  /* 退回软件渲染器（flags 传 0） */
            }
            if (renderer) {  /* 渲染器已就绪，查询其信息用于日志与后续纹理格式判断 */
                if (!SDL_GetRendererInfo(renderer, &renderer_info))  /* 成功填充全局 renderer_info 时返回 0 */
                    av_log(NULL, AV_LOG_VERBOSE, "Initialized %s renderer.\n", renderer_info.name);  /* 输出所用渲染驱动名称（如 direct3d/opengl） */
            }
            if (!renderer || !renderer_info.num_texture_formats) {  /* 仍无渲染器，或该渲染器不支持任何纹理格式（无法上传 YUV 帧） */
                av_log(NULL, AV_LOG_FATAL, "Failed to create window or renderer: %s", SDL_GetError());  /* 打印致命原因 */
                do_exit(NULL);  /* 无法显示视频，清理并退出 */
            }
        }
    }

    /* ---------- 阶段 2：打开输入流并启动解码/播放线程 ---------- */
    is = stream_open(input_filename, file_iformat);  /* 分配 VideoState，探测格式、打开解码器与滤镜，并启动读/解码/显示/音频线程 */
    if (!is) {  /* 打开流失败（文件不存在、格式不支持、解码器缺失等） */
        av_log(NULL, AV_LOG_FATAL, "Failed to initialize VideoState!\n");  /* 打印致命错误 */
        do_exit(NULL);  /* 统一清理并退出，不返回 main */
    }

    /* ---------- 阶段 3：进入主事件循环（阻塞直到播放结束或收到退出信号） ---------- */
    event_loop(is);  /* 处理 SDL 键盘/鼠标/窗口事件与关闭请求，内部结束时调用 do_exit 收尾 */

    /* never returns */

    return 0;  /* 语法兜底：正常播放路径由 do_exit 终止进程，控制流不会到达此处 */
}
