# CE cdev 主机回归测试

本目录在不接触板子的前提下验证 `bsp/drivers/ce/sunxi_ce_cdev.c` 的错误路径资源管理。
测试把驱动源文件直接编进测试程序，并用 `mock_kernel.c` 替代内核 API。

## 运行

```sh
cd bsp/drivers/ce/tests/host
make check          # 构建并运行全部用例
make verbose        # 显示每个用例名
```

要求：主机 gcc，无需内核头文件。kbuild 不会构建本目录。

## 覆盖内容

- ioctl 互斥锁在每条失败路径上配对释放。
- `copy_from_user` 部分失败、`copy_to_user` 失败时的缓冲区所有权与返回值。
- 驱动只 `kfree` 自己分配的内存；检测用户指针释放、重复释放和泄漏。
- `sunxi_ce_hw_init` 各阶段失败时按逆序关闭时钟、复位、映射和中断。
- 必需时钟或复位返回 NULL 时初始化失败；可选时钟允许缺失。
- `free_irq` 先于 `iounmap`，中断停止后才解除寄存器映射。
- `sunxi_ce_setup_cdev` / `sunxi_ce_exit_cdev` / module init/exit 的失败展开与释放顺序。
- 通道申请的 `put_user` 失败回收，以及 `CE_IOC_FREE` 和五个 crypto ioctl 的
  channel_id 上下界校验与有效上界转发。
- hwrng 注册失败后的展开，以及 module exit 在硬件拆除前注销 hwrng。

## 对旧版本取基线

`CDEV_SRC` 可指向任意版本的驱动副本，例如修复前的文件：

```sh
git show <baseline-commit>:bsp/drivers/ce/sunxi_ce_cdev.c > /tmp/sunxi_ce_cdev_baseline.c
make check CDEV_SRC=/tmp/sunxi_ce_cdev_baseline.c
```

基线版本预期大量失败；当前版本必须 65/65 通过。
