// world - AUR1 容器层：Little-Endian 读写、文件头、块 framing、块 CRC、可选 RLE（S4）。
//
// 本层只负责「字节」：语义（机器/传送带/区块/玩家）在 SaveReader/SaveWriter 里。
// 独立拆出来是为了让 Migration 写出 v1 文件、以及让测试直接构造坏字节。
//
// 文件头（v2，56 字节）：
//   magic[4] | SaveVersion u16 | HeaderSize u16 | SimApiVersion u32 |
//   DataSchemaVersion u32 | WorldGenVersion u32 | SaveFlags u32 | Seed u32 |
//   Tick u64 | PlaytimeSeconds u64 | BuildNumber u32 | BlockCount u32 | HeaderCRC u32
//
// 文件头（v1，44 字节）：
//   magic[4] | SaveVersion u16 = 1 | HeaderSize u16 = 44 | DataSchemaVersion u32 |
//   BuildNumber u32 | Seed u32 | Tick u64 | PlaytimeSeconds u64 | BlockCount u32 |
//   HeaderCRC u32
//
// 块头（20 字节）：
//   Type u32 | FormatVersion u16 | Flags u16 | UncompressedSize u32 |
//   StoredSize u32 | PayloadCRC u32
//
// HeaderCRC 覆盖 HeaderSize-4 字节；PayloadCRC 覆盖**落盘**（压缩后）负载。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace World::Save::Binary
{

inline constexpr std::size_t HeaderSizeV1 = 44;
inline constexpr std::size_t HeaderSizeV2 = 56;
inline constexpr std::size_t BlockHeaderSize = 20;

class Writer
{
public:
    void Clear() noexcept
    {
        Data.clear();
    }

    void U8(std::uint8_t Value)
    {
        Data.push_back(Value);
    }

    void U16(std::uint16_t Value)
    {
        U8(static_cast<std::uint8_t>(Value & 0xFFu));
        U8(static_cast<std::uint8_t>((Value >> 8) & 0xFFu));
    }

    void U32(std::uint32_t Value)
    {
        U8(static_cast<std::uint8_t>(Value & 0xFFu));
        U8(static_cast<std::uint8_t>((Value >> 8) & 0xFFu));
        U8(static_cast<std::uint8_t>((Value >> 16) & 0xFFu));
        U8(static_cast<std::uint8_t>((Value >> 24) & 0xFFu));
    }

    void U64(std::uint64_t Value)
    {
        for (int Shift = 0; Shift < 64; Shift += 8)
        {
            U8(static_cast<std::uint8_t>((Value >> Shift) & 0xFFu));
        }
    }

    void I32(std::int32_t Value)
    {
        U32(static_cast<std::uint32_t>(Value));
    }

    void I64(std::int64_t Value)
    {
        U64(static_cast<std::uint64_t>(Value));
    }

    void Bytes(std::span<const std::uint8_t> InBytes)
    {
        Data.insert(Data.end(), InBytes.begin(), InBytes.end());
    }

    /// u16 长度前缀 + UTF-8 字节。超过 65535 返回 false（调用者应先按业务上限检查）。
    bool String(std::string_view Text)
    {
        if (Text.size() > 0xFFFFu)
        {
            return false;
        }
        U16(static_cast<std::uint16_t>(Text.size()));
        Data.insert(Data.end(), Text.begin(), Text.end());
        return true;
    }

    const std::vector<std::uint8_t>& Get() const noexcept
    {
        return Data;
    }

    std::vector<std::uint8_t>& Get() noexcept
    {
        return Data;
    }

    std::size_t Size() const noexcept
    {
        return Data.size();
    }

private:
    std::vector<std::uint8_t> Data;
};

class Reader
{
public:
    explicit Reader(std::span<const std::uint8_t> InBytes) : Data(InBytes)
    {
    }

    bool U8(std::uint8_t& OutValue)
    {
        if (Remaining() < 1)
        {
            return false;
        }
        OutValue = Data[Position++];
        return true;
    }

    bool U16(std::uint16_t& OutValue)
    {
        if (Remaining() < 2)
        {
            return false;
        }
        OutValue = static_cast<std::uint16_t>(Data[Position]) |
                   static_cast<std::uint16_t>(static_cast<std::uint16_t>(Data[Position + 1]) << 8);
        Position += 2;
        return true;
    }

    bool U32(std::uint32_t& OutValue)
    {
        if (Remaining() < 4)
        {
            return false;
        }
        OutValue = static_cast<std::uint32_t>(Data[Position]) |
                   (static_cast<std::uint32_t>(Data[Position + 1]) << 8) |
                   (static_cast<std::uint32_t>(Data[Position + 2]) << 16) |
                   (static_cast<std::uint32_t>(Data[Position + 3]) << 24);
        Position += 4;
        return true;
    }

    bool U64(std::uint64_t& OutValue)
    {
        if (Remaining() < 8)
        {
            return false;
        }
        OutValue = 0;
        for (int Shift = 0; Shift < 64; Shift += 8)
        {
            OutValue |= static_cast<std::uint64_t>(Data[Position++]) << Shift;
        }
        return true;
    }

    bool I32(std::int32_t& OutValue)
    {
        std::uint32_t Raw = 0;
        if (!U32(Raw))
        {
            return false;
        }
        OutValue = static_cast<std::int32_t>(Raw);
        return true;
    }

    bool I64(std::int64_t& OutValue)
    {
        std::uint64_t Raw = 0;
        if (!U64(Raw))
        {
            return false;
        }
        OutValue = static_cast<std::int64_t>(Raw);
        return true;
    }

    bool Bytes(std::size_t Count, std::vector<std::uint8_t>& OutBytes)
    {
        if (Remaining() < Count)
        {
            return false;
        }
        OutBytes.assign(Data.begin() + static_cast<std::ptrdiff_t>(Position),
                        Data.begin() + static_cast<std::ptrdiff_t>(Position + Count));
        Position += Count;
        return true;
    }

    bool Bytes(std::size_t Count, std::span<const std::uint8_t>& OutBytes)
    {
        if (Remaining() < Count)
        {
            return false;
        }
        OutBytes = Data.subspan(Position, Count);
        Position += Count;
        return true;
    }

    bool String(std::string& OutText, std::size_t MaxLength)
    {
        std::uint16_t Length = 0;
        if (!U16(Length) || Length > MaxLength || Remaining() < Length)
        {
            return false;
        }
        OutText.assign(reinterpret_cast<const char*>(Data.data() + Position), Length);
        Position += Length;
        return true;
    }

    bool Skip(std::size_t Count)
    {
        if (Remaining() < Count)
        {
            return false;
        }
        Position += Count;
        return true;
    }

    std::size_t Position = 0;
    std::size_t Remaining() const noexcept
    {
        return Data.size() - Position;
    }
    bool AtEnd() const noexcept
    {
        return Position == Data.size();
    }

private:
    std::span<const std::uint8_t> Data;
};

struct Header
{
    std::uint16_t SaveVersion = CurrentSaveVersion;
    std::uint16_t HeaderSize = static_cast<std::uint16_t>(HeaderSizeV2);
    std::uint32_t SimApiVersion = Sim::SimApiVersion;
    std::uint32_t DataSchemaVersion = Data::DataSchemaVersion;
    std::uint32_t WorldGenVersion = CurrentWorldGenVersion;
    std::uint32_t SaveFlags = 0;
    std::uint32_t Seed = 0;
    std::uint64_t Tick = 0;
    std::uint64_t PlaytimeSeconds = 0;
    std::uint32_t BuildNumber = CurrentSaveBuildNumber;
    std::uint32_t BlockCount = 0; // 含 End 块
};

struct Block
{
    std::uint32_t Type = 0;
    std::uint16_t FormatVersion = CurrentBlockFormatVersion;
    std::vector<std::uint8_t> Payload; // 解压后的负载
};

struct ContainerStats
{
    std::uint64_t FileBytes = 0;
    std::uint64_t UncompressedPayloadBytes = 0;
    std::uint64_t StoredPayloadBytes = 0;
    std::uint32_t Blocks = 0;
    std::uint32_t RleBlocks = 0;
    std::uint32_t UnknownBlocks = 0;
};

bool EncodeHeader(const Header& HeaderValue,
                  std::vector<std::uint8_t>& OutHeader,
                  std::string* OutError = nullptr);

bool ReadHeader(std::span<const std::uint8_t> Bytes,
                Header& OutHeader,
                std::string* OutError = nullptr);

/// 写完整文件字节：文件头 + 所有块 + 自动追加的 End 块。
/// 会自动把 BlockCount / SaveFlags 写进 HeaderValue 的副本。
bool WriteContainer(Header HeaderValue,
                    const std::vector<Block>& Blocks,
                    bool bCompressBlocks,
                    std::vector<std::uint8_t>& OutBytes,
                    ContainerStats* OutStats = nullptr,
                    std::string* OutError = nullptr);

/// 解析完整文件字节：验证 magic/版本/头部 CRC/每块 CRC/大小/End/尾部无垃圾。
bool ReadContainer(std::span<const std::uint8_t> Bytes,
                   Header& OutHeader,
                   std::vector<Block>& OutBlocks,
                   ContainerStats* OutStats = nullptr,
                   std::string* OutError = nullptr);

} // namespace World::Save::Binary
