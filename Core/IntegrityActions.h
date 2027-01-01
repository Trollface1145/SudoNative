#pragma once

#include <QString>

#include "Core/Types.h"

namespace Sn {

struct IntegrityChangeResult {
    bool ok = false;
    unsigned long win32Error = 0;
    long ntstatus = 0;
    IntegrityLevel from = IntegrityLevel::Unknown;
    IntegrityLevel to = IntegrityLevel::Unknown;
    QString message;
};

// 目标完整性级别对应的 SID 字符串（S-1-16-xxxx）
QString integritySidString(IntegrityLevel level);

// 仅允许「高完整性 → 低完整性」的降级；拒绝升权与相同级别。
// 调用方负责保护规则（自身/系统关键/受保护进程）与二次确认。
IntegrityChangeResult changeIntegrityLevel(quint32 pid, IntegrityLevel target);

} // namespace Sn
