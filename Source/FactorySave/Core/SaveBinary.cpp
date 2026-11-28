// world - AUR1 容器层实现（S4）
#include "FactorySave/Core/SaveBinary.h"

#include "FactorySave/Core/Crc32.h"
#include "FactorySave/Core/RleCodec.h"

#include <algorithm>
#include <cstring>

namespace World::Save::Binary
{

namespace
{

void SetBinaryError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

std::string BlockLabel(std::size_t Index)
{
    return "block " + std::to_string(Index);
}

} // namespace

bool EncodeHeader(const Header& HeaderValue, std::vector<std::uint8_t>& OutHeader,
                  std::string* OutError)
{
    Writer Out;
    Out.Bytes(std::span<const std::uint8_t>(SaveMagic.data(), SaveMagic.size()));

    if (HeaderValue.SaveVersion == SaveVersionV1)
    {
        Out.U16(SaveVersionV1);
        Out.U16(static_cast<std::uint16_t>(HeaderSizeV1));
        Out.U32(HeaderValue.DataSchemaVersion);
        Out.U32(HeaderValue.BuildNumber);
        Out.U32(HeaderValue.Seed);
        Out.U64(HeaderValue.Tick);
        Out.U64(HeaderValue.PlaytimeSeconds);
        Out.U32(HeaderValue.BlockCount);
    }
    else if (HeaderValue.SaveVersion == CurrentSaveVersion ||
             HeaderValue.SaveVersion == SaveVersionV4 ||
             HeaderValue.SaveVersion == SaveVersionV3 ||
             HeaderValue.SaveVersion == SaveVersionV2)
    {
        // v2/v3/v4 共用 56 字节头布局；v3 多一个 Pipes 块，v4 再多一个 Space 块。
        Out.U16(HeaderValue.SaveVersion);
        Out.U16(static_cast<std::uint16_t>(HeaderSizeV2));
        Out.U32(HeaderValue.SimApiVersion);
        Out.U32(HeaderValue.DataSchemaVersion);
        Out.U32(HeaderValue.WorldGenVersion);
        Out.U32(HeaderValue.SaveFlags);
        Out.U32(HeaderValue.Seed);
        Out.U64(HeaderValue.Tick);
        Out.U64(HeaderValue.PlaytimeSeconds);
        Out.U32(HeaderValue.BuildNumber);
        Out.U32(HeaderValue.BlockCount);
    }
    else
    {
        SetBinaryError(OutError, "cannot encode unsupported save version " +
                               std::to_string(HeaderValue.SaveVersion));
        return false;
    }

    // 头部 CRC 覆盖除最后一?CRC 字段之外的全部字节
const std::uint32_t HeaderCrc = Crc32::Compute(Out.Get());
    Out.U32(HeaderCrc);
    OutHeader = Out.Get();
    return true;
}

bool ReadHeader(std::span<const std::uint8_t> Bytes, Header& OutHeader, std::string* OutError)
{
    if (Bytes.size() < 8)
    {
        SetBinaryError(OutError, "save header truncated");
        return false;
    }

    if (!std::equal(SaveMagic.begin(), SaveMagic.end(), Bytes.begin()))
    {
        SetBinaryError(OutError, "bad save magic (expected AUR1)");
        return false;
    }

    Reader Prefix(Bytes);
    std::uint16_t Version = 0;
    std::uint16_t HeaderSize = 0;
    if (!Prefix.Skip(4) || !Prefix.U16(Version) || !Prefix.U16(HeaderSize))
    {
        SetBinaryError(OutError, "save header truncated");
        return false;
    }

    std::size_t ExpectedHeaderSize = 0;
    if (Version == SaveVersionV1)
    {
        ExpectedHeaderSize = HeaderSizeV1;
    }
    else if (Version == CurrentSaveVersion || Version == SaveVersionV4 ||
             Version == SaveVersionV3 || Version == SaveVersionV2)
    {
        // v2/v3/v4 共用 56 字节头布局。
        ExpectedHeaderSize = HeaderSizeV2;
    }
    else
    {
        SetBinaryError(OutError, "unsupported save version " + std::to_string(Version) +
                               " (current " + std::to_string(CurrentSaveVersion) + ")");
        return false;
    }

    if (HeaderSize != ExpectedHeaderSize)
    {
        SetBinaryError(OutError, "unexpected header size " + std::to_string(HeaderSize) +
                               " for save version " + std::to_string(Version));
        return false;
    }
    if (Bytes.size() < HeaderSize)
    {
        SetBinaryError(OutError, "save header truncated");
        return false;
    }

    const std::uint32_t StoredCrc =
        static_cast<std::uint32_t>(Bytes[HeaderSize - 4]) |
        (static_cast<std::uint32_t>(Bytes[HeaderSize - 3]) << 8) |
        (static_cast<std::uint32_t>(Bytes[HeaderSize - 2]) << 16) |
        (static_cast<std::uint32_t>(Bytes[HeaderSize - 1]) << 24);
    const std::uint32_t ComputedCrc = Crc32::Compute(Bytes.first(HeaderSize - 4));
    if (StoredCrc != ComputedCrc)
    {
        SetBinaryError(OutError, "save header CRC mismatch");
        return false;
    }

    Reader Fields(Bytes.first(HeaderSize - 4));
    Header Parsed;
    Parsed.SaveVersion = Version;
    Parsed.HeaderSize = HeaderSize;
    Parsed.SimApiVersion = 0;
    Parsed.WorldGenVersion = 0;
    Parsed.SaveFlags = 0;

    if (!Fields.Skip(8))
    {
        SetBinaryError(OutError, "save header truncated");
        return false;
    }

    if (Version == SaveVersionV1)
    {
        if (!Fields.U32(Parsed.DataSchemaVersion) || !Fields.U32(Parsed.BuildNumber) ||
            !Fields.U32(Parsed.Seed) || !Fields.U64(Parsed.Tick) ||
            !Fields.U64(Parsed.PlaytimeSeconds) || !Fields.U32(Parsed.BlockCount))
        {
            SetBinaryError(OutError, "save header truncated");
            return false;
        }
    }
    else
    {
        if (!Fields.U32(Parsed.SimApiVersion) || !Fields.U32(Parsed.DataSchemaVersion) ||
            !Fields.U32(Parsed.WorldGenVersion) || !Fields.U32(Parsed.SaveFlags) ||
            !Fields.U32(Parsed.Seed) || !Fields.U64(Parsed.Tick) ||
            !Fields.U64(Parsed.PlaytimeSeconds) || !Fields.U32(Parsed.BuildNumber) ||
            !Fields.U32(Parsed.BlockCount))
        {
            SetBinaryError(OutError, "save header truncated");
            return false;
        }
    }

    if (Parsed.BlockCount == 0 || Parsed.BlockCount > MaxSaveBlocks)
    {
        SetBinaryError(OutError, "save block count out of range");
        return false;
    }

    OutHeader = Parsed;
    return true;
}

bool WriteContainer(Header HeaderValue, const std::vector<Block>& Blocks, bool bCompressBlocks,
                    std::vector<std::uint8_t>& OutBytes, ContainerStats* OutStats,
                    std::string* OutError)
{
    if (Blocks.size() + 1u > MaxSaveBlocks)
    {
        SetBinaryError(OutError, "too many save blocks");
        return false;
    }

    std::vector<std::uint8_t> Body;
    ContainerStats Stats;
    uint32_t RleBlocks = 0;

    for (std::size_t Index = 0; Index < Blocks.size(); ++Index)
    {
        const Block& Current = Blocks[Index];
        if (Current.Type == static_cast<std::uint32_t>(BlockType::End))
        {
            SetBinaryError(OutError, BlockLabel(Index) + ": End block is written automatically");
            return false;
        }
        if (!IsKnownBlockType(Current.Type))
        {
            SetBinaryError(OutError, BlockLabel(Index) + ": unknown block type " +
                                   std::to_string(Current.Type));
            return false;
        }
        if (Current.FormatVersion == 0 || Current.FormatVersion > CurrentBlockFormatVersion)
        {
            SetBinaryError(OutError, BlockLabel(Index) + ": unsupported block format version");
            return false;
        }
        if (Current.Payload.size() > MaxBlockPayloadBytes)
        {
            SetBinaryError(OutError, BlockLabel(Index) + ": payload too large");
            return false;
        }

        const std::vector<std::uint8_t>* Stored = &Current.Payload;
        std::vector<std::uint8_t> Compressed;
        std::uint16_t Flags = 0;
        if (bCompressBlocks && !Current.Payload.empty())
        {
            Compressed = RleCodec::Encode(Current.Payload);
            if (Compressed.size() < Current.Payload.size())
            {
                Stored = &Compressed;
                Flags |= BlockFlagRle;
                ++RleBlocks;
            }
        }

        if (Stored->size() > 0xFFFFFFFFu)
        {
            SetBinaryError(OutError, BlockLabel(Index) + ": stored payload too large");
            return false;
        }

        Writer BlockHeader;
        BlockHeader.U32(Current.Type);
        BlockHeader.U16(Current.FormatVersion);
        BlockHeader.U16(Flags);
        BlockHeader.U32(static_cast<std::uint32_t>(Current.Payload.size()));
        BlockHeader.U32(static_cast<std::uint32_t>(Stored->size()));
        BlockHeader.U32(Crc32::Compute(*Stored));
        BlockHeader.Bytes(*Stored);

        Body.insert(Body.end(), BlockHeader.Get().begin(), BlockHeader.Get().end());
        Stats.UncompressedPayloadBytes += Current.Payload.size();
        Stats.StoredPayloadBytes += Stored->size();
    }

    // End 块：无负载、CRC ?0（空字节流的 CRC-32 ?0）
Writer EndBlock;
    EndBlock.U32(static_cast<std::uint32_t>(BlockType::End));
    EndBlock.U16(CurrentBlockFormatVersion);
    EndBlock.U16(0);
    EndBlock.U32(0);
    EndBlock.U32(0);
    EndBlock.U32(Crc32::Compute({}));
    Body.insert(Body.end(), EndBlock.Get().begin(), EndBlock.Get().end());

    HeaderValue.BlockCount = static_cast<std::uint32_t>(Blocks.size() + 1u);
    if (RleBlocks > 0)
    {
        HeaderValue.SaveFlags |= BlockFlagRle;
    }

    std::vector<std::uint8_t> HeaderBytes;
    if (!EncodeHeader(HeaderValue, HeaderBytes, OutError))
    {
        return false;
    }

    OutBytes.clear();
    OutBytes.reserve(HeaderBytes.size() + Body.size());
    OutBytes.insert(OutBytes.end(), HeaderBytes.begin(), HeaderBytes.end());
    OutBytes.insert(OutBytes.end(), Body.begin(), Body.end());

    Stats.FileBytes = OutBytes.size();
    Stats.Blocks = static_cast<std::uint32_t>(Blocks.size() + 1u);
    Stats.RleBlocks = RleBlocks;
    if (OutStats != nullptr)
    {
        *OutStats = Stats;
    }
    return true;
}

bool ReadContainer(std::span<const std::uint8_t> Bytes, Header& OutHeader,
                   std::vector<Block>& OutBlocks, ContainerStats* OutStats,
                   std::string* OutError)
{
    Header ParsedHeader;
    if (!ReadHeader(Bytes, ParsedHeader, OutError))
    {
        return false;
    }

    Reader In(Bytes);
    if (!In.Skip(ParsedHeader.HeaderSize))
    {
        SetBinaryError(OutError, "save header truncated");
        return false;
    }

    std::vector<Block> Blocks;
    ContainerStats Stats;
    bool bSeenEnd = false;

    while (!bSeenEnd)
    {
        if (Blocks.size() + 1u > MaxSaveBlocks)
        {
            SetBinaryError(OutError, "too many save blocks");
            return false;
        }
        if (In.Remaining() < BlockHeaderSize)
        {
            SetBinaryError(OutError, "truncated block header (missing End block?)");
            return false;
        }

        std::uint32_t Type = 0;
        std::uint16_t FormatVersion = 0;
        std::uint16_t Flags = 0;
        std::uint32_t UncompressedSize = 0;
        std::uint32_t StoredSize = 0;
        std::uint32_t StoredCrc = 0;
        if (!In.U32(Type) || !In.U16(FormatVersion) || !In.U16(Flags) ||
            !In.U32(UncompressedSize) || !In.U32(StoredSize) || !In.U32(StoredCrc))
        {
            SetBinaryError(OutError, "truncated block header");
            return false;
        }

        if (Type == static_cast<std::uint32_t>(BlockType::End))
        {
            if (Flags != 0 || UncompressedSize != 0 || StoredSize != 0 ||
                StoredCrc != Crc32::Compute({}))
            {
                SetBinaryError(OutError, "malformed End block");
                return false;
            }
            bSeenEnd = true;
            break;
        }

        if (FormatVersion == 0 || FormatVersion > CurrentBlockFormatVersion)
        {
            SetBinaryError(OutError, "block has unsupported format version");
            return false;
        }
        if ((Flags & ~BlockFlagRle) != 0)
        {
            SetBinaryError(OutError, "block has unknown flags");
            return false;
        }
        if (UncompressedSize > MaxBlockPayloadBytes || StoredSize > MaxBlockPayloadBytes)
        {
            SetBinaryError(OutError, "block payload exceeds allowed size");
            return false;
        }
        if (In.Remaining() < StoredSize)
        {
            SetBinaryError(OutError, "truncated block payload");
            return false;
        }

        std::vector<std::uint8_t> Stored;
        if (!In.Bytes(StoredSize, Stored))
        {
            SetBinaryError(OutError, "truncated block payload");
            return false;
        }
        if (Crc32::Compute(Stored) != StoredCrc)
        {
            SetBinaryError(OutError, "block CRC mismatch (type " + std::to_string(Type) + ")");
            return false;
        }

        Block Parsed;
        Parsed.Type = Type;
        Parsed.FormatVersion = FormatVersion;
        if ((Flags & BlockFlagRle) != 0)
        {
            std::string RleError;
            if (!RleCodec::Decode(Stored, UncompressedSize, Parsed.Payload, &RleError))
            {
                SetBinaryError(OutError, "block RLE decode failed: " + RleError);
                return false;
            }
            ++Stats.RleBlocks;
        }
        else
        {
            if (UncompressedSize != StoredSize)
            {
                SetBinaryError(OutError, "block sizes disagree without RLE flag");
                return false;
            }
            Parsed.Payload = std::move(Stored);
        }

        if (!IsKnownBlockType(Type))
        {
            ++Stats.UnknownBlocks;
        }
        Stats.UncompressedPayloadBytes += Parsed.Payload.size();
        Stats.StoredPayloadBytes += StoredSize;
        Blocks.push_back(std::move(Parsed));
    }

    if (!bSeenEnd)
    {
        SetBinaryError(OutError, "save has no End block");
        return false;
    }
    if (Blocks.size() + 1u != ParsedHeader.BlockCount)
    {
        SetBinaryError(OutError, "save block count mismatch");
        return false;
    }
    if (!In.AtEnd())
    {
        SetBinaryError(OutError, "save has trailing bytes after End block");
        return false;
    }

    Stats.FileBytes = Bytes.size();
    Stats.Blocks = static_cast<std::uint32_t>(Blocks.size() + 1u);
    if (OutStats != nullptr)
    {
        *OutStats = Stats;
    }
    OutHeader = ParsedHeader;
    OutBlocks = std::move(Blocks);
    return true;
}

} // namespace World::Save::Binary
