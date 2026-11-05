#pragma once

namespace testbed {

/// 跑全部自动用例（通信库 + 参数配置控件 + 线程投递），返回失败项数。
/// 调用前必须已存在 QApplication（控件与主窗口用例需要）。
int runSelfTest();

}
