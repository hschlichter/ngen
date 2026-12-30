#include "codecolors.h"

auto kindColorVec(NodeKind kind) -> ImVec4 {
    return colorVec(kindColor(kind));
}

auto kindColor(NodeKind kind) -> ImU32 {
    switch (kind) {
        case NodeKind::Class:
            return IM_COL32(0x70, 0xba, 0xfa, 0xff);
        case NodeKind::Struct:
            return IM_COL32(0x7f, 0xd1, 0xb9, 0xff);
        case NodeKind::Union:
            return IM_COL32(0x9f, 0xd6, 0xe8, 0xff);
        case NodeKind::Enum:
            return IM_COL32(0xc5, 0xa5, 0xf5, 0xff);
        case NodeKind::Function:
            return IM_COL32(0xf0, 0xa3, 0x5e, 0xff);
        case NodeKind::Method:
            return IM_COL32(0xe0, 0xb8, 0x8a, 0xff);
        case NodeKind::Field:
        case NodeKind::Variable:
            return neutralColor;
        case NodeKind::TypeAlias:
            return IM_COL32(0xb8, 0xc2, 0x7a, 0xff);
        default:
            return textColor;
    }
}
