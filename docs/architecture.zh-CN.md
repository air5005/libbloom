# cbloom 架构说明

## 定位

cbloom 是一个独立的纯 C11 公共库，不是 VPP 插件，也不依赖 VPP。
接口按 VPP/DPDK 一类数据面的 frame/burst 处理方式设计：调用方先批量计算
64 位哈希，再一次提交整批数据，查询结果可写成逐项字节、位数组或最多
64 项的单个掩码。

## 数据结构

每个 block 为 256 bit，由 8 个 32-bit lane 组成。一个键只访问一个
block，并在每个 lane 中设置一个 bit，共 8 个探针：

1. 哈希高 32 位通过乘法缩放映射到 block；
2. 哈希低 32 位分别乘以 8 个盐值；
3. 每个乘积的高 5 位选择对应 lane 中的一个 bit；
4. 查询时，8 个目标 bit 全部存在才返回“可能存在”。

这种 split-block 布局将一次查询的随机内存访问限制为一个 32-byte
block。Bloom Filter 仍保持“不会漏报已插入项”的性质；误报率由容量、
已插入次数和目标误报率共同决定。

## SIMD 与运行时调度

- 标量路径：所有 C11 平台可用；
- AVX2：一个 256-bit 寄存器同时生成和检查 8 个 lane；
- AVX-512：使用掩码 load/store 和 512-bit 比较，供目标机显式评测；
- AArch64 NEON：使用两个 128-bit 向量处理 8 个 lane；
- atomic scalar：使用 relaxed 原子 OR/load，支持多写者。

库不要求整个程序使用 `-mavx2` 或 `-mavx512`。x86 SIMD 函数通过目标
函数属性单独编译，初始化时用 CPUID 选择后端。因为原生 block 是
256 bit，`AUTO` 在 x86 上优先 AVX2；AVX-512 可通过配置显式选择。

## 批处理方式

推荐在数据面先抽取并哈希一整个 frame，再调用批量查询：

```c
uint64_t hashes[64];
uint64_t hit_mask;
size_t hit_count;

/* hashes[] 由当前 frame 的 flow key 计算得到。 */
cbloom_lookup_hash_batch_mask64(
    filter, hashes, frame_count, &hit_mask, &hit_count);

while (hit_mask != 0) {
    unsigned int index = (unsigned int)__builtin_ctzll(hit_mask);
    /* 处理 frame[index]。 */
    hit_mask &= hit_mask - 1;
}
```

超过 64 项时可使用 `cbloom_lookup_hash_batch_bits()`，或者需要逐项结果时
使用 `cbloom_lookup_hash_batch()`。

## 并发模型

默认模式面向“离线构建、在线只读”，这是吞吐最高的方式。若多个线程会
同时插入，设置 `CBLOOM_F_ATOMIC_WRITES`；该模式强制使用标量原子后端。
`cbloom_clear()` 和 `cbloom_destroy()` 始终要求调用方独占对象。

`insert_calls` 是插入调用次数而不是去重后的基数，因此重复插入会让报告的
估算误报率偏保守。

## 工程取舍

Bloom Filter 的基本算法不复杂，真正需要工程化处理的是哈希契约、容量
溢出、对齐分配、CPU 特性检测、并发写入、批量结果布局和跨后端一致性。
本库将这些边界固化在较小的 ABI 中，并用 cmocka、严格覆盖率门槛和
Sanitizer 验证。若未来需要删除元素，应新增 counting Bloom 或 stable
Bloom 类型，而不应改变当前 bitset 的语义。
