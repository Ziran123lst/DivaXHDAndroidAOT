// divax-port — 存档 / 内容 / 存储类 HLE（DIVA X / CUSA02908）
//
// 覆盖 SaveData (10)、SaveDataDialog (5)、PlayGo (10)、AppContent (5)、
// ContentSearch (5)、ContentExport (5)、UsbStorage (9)，共 49 个导入。
// SaveData 的 Mount2/Umount/DirNameSearch/Delete 是真实现，挂载点直接映射宿主目录。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <string>

namespace divaft {

size_t RegisterStorageDivaxHle(HleWire& wire);

// 存档目录所用的 titleId（决定宿主路径 <游戏根>/savedata/<titleId>/）。
void DivaxSaveDataSetTitleId(const char* title_id);
// 诊断：当前挂载点与宿主目录（未挂载时为空）。
std::string DivaxSaveDataMountPoint();
std::string DivaxSaveDataMountHostPath();
void DivaxSaveDataReset();

}  // namespace divaft
