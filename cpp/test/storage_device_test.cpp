//---------------------------------------------------------------------------
//
// SCSI2Pi, SCSI device emulator and SCSI tools for the Raspberry Pi
//
// Copyright (C) 2022-2026 Uwe Seimet
//
//---------------------------------------------------------------------------

#include "mocks.h"
#include "controllers/controller_factory.h"
#include "devices/storage_device.h"
#include "shared/s2p_exceptions.h"

using namespace memory_util;

pair<shared_ptr<MockAbstractController>, shared_ptr<MockStorageDevice>> CreateStorageDevice()
{
    auto controller = make_shared<NiceMock<MockAbstractController>>(0);
    auto device = make_shared<MockStorageDevice>();
    EXPECT_EQ("", device->Init());
    EXPECT_TRUE(controller->AddDevice(device));

    return {controller, device};
}

TEST(StorageDeviceTest, SetGetFilename)
{
    MockStorageDevice device;

    device.SetFilename("filename");
    EXPECT_EQ("filename", device.GetFilename());
}

TEST(StorageDeviceTest, ValidateFile)
{
    MockStorageDevice device;

    EXPECT_THROW(device.ValidateFile(), IoException)<< "Invalid block count";

    device.SetBlockCount(1);
    EXPECT_THROW(device.ValidateFile(), IoException)<< "Missing filename";

    device.SetFilename("/non_existing_file");
    EXPECT_THROW(device.ValidateFile(), IoException);

    device.SetBlockCount(1);
    const auto &filename = CreateTempFile(1);
    device.SetFilename(filename.string());
    device.SetReadOnly(false);
    device.SetProtectable(true);
    device.ValidateFile();
    EXPECT_FALSE(device.IsReadOnly());
    EXPECT_TRUE(device.IsProtectable());
    EXPECT_FALSE(device.IsStopped());
    EXPECT_FALSE(device.IsRemoved());
    EXPECT_FALSE(device.IsLocked());

    permissions(filename, perms::owner_read);
    device.SetReadOnly(false);
    device.SetProtectable(true);
    device.ValidateFile();
    EXPECT_TRUE(device.IsReadOnly());
    EXPECT_FALSE(device.IsProtectable());
    EXPECT_FALSE(device.IsProtected());
    EXPECT_FALSE(device.IsStopped());
    EXPECT_FALSE(device.IsRemoved());
    EXPECT_FALSE(device.IsLocked());
}

TEST(StorageDeviceTest, CheckWritePreconditions)
{
    MockStorageDevice device;
    device.SetProtectable(true);

    device.SetProtected(false);
    device.CheckWritePreconditions();

    device.SetProtected(true);
    EXPECT_THROW(device.CheckWritePreconditions(), ScsiException);

    device.SetProtected(false);
    device.CheckWritePreconditions();

    device.SetReadOnly(true);
    EXPECT_THROW(device.CheckWritePreconditions(), ScsiException);
}

TEST(StorageDeviceTest, PreventAllowMediumRemoval)
{
    auto [controller, device] = CreateStorageDevice();

    Dispatch(*device, PREVENT_ALLOW_MEDIUM_REMOVAL, NOT_READY, INITIALIZING_COMMAND_REQUIRED,
        "PREVENT/ALLOW MEDIUM REMOVAL must fail because device is not ready");

    device->SetReady(true);

    EXPECT_CALL(*controller, Status);
    Dispatch(*device, PREVENT_ALLOW_MEDIUM_REMOVAL);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_FALSE(device->IsLocked());

    controller->SetCdbByte(4, 1);
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, PREVENT_ALLOW_MEDIUM_REMOVAL);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_TRUE(device->IsLocked());
}

TEST(StorageDeviceTest, StartStopUnit)
{
    auto [controller, device] = CreateStorageDevice();

    device->SetRemovable(true);

    // Stop/Unload
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_TRUE(device->IsStopped());

    // Stop/Load
    controller->SetCdbByte(4, 0x02);
    device->SetReady(true);
    device->SetLocked(false);
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());

    // Stop/Load
    controller->SetCdbByte(4, 0x02);
    device->SetReady(true);
    device->SetReady(false);
    Dispatch(*device, START_STOP, ILLEGAL_REQUEST, MEDIA_LOAD_OR_EJECT_FAILED,
        "START/STOP must fail because device is not ready");

    // Stop/Load
    controller->SetCdbByte(4, 0x02);
    device->SetReady(true);
    device->SetLocked(true);
    Dispatch(*device, START_STOP, ILLEGAL_REQUEST, MEDIA_LOAD_OR_EJECT_FAILED,
        "LOAD/EJECT must fail because device is locked");

    // Start/Unload
    controller->SetCdbByte(4, 0x01);
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_FALSE(device->IsStopped());

    // Start/Load
    controller->SetCdbByte(4, 0x03);
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());

    // Start/Load with previous medium
    controller->SetCdbByte(4, 0x02);
    device->SetLocked(false);
    device->SetFilename("filename");
    EXPECT_TRUE(device->GetLastFilename().empty());
    EXPECT_CALL(*controller, Status);
    // Eject existing medium
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_TRUE(device->GetFilename().empty());
    EXPECT_EQ("filename", device->GetLastFilename());
    // Re-load medium
    device->SetFilename("filename");
    device->ReserveFile();
    controller->SetCdbByte(4, 0x03);
    EXPECT_CALL(*controller, Status).Times(0);
    Dispatch(*device, START_STOP, ILLEGAL_REQUEST, MEDIA_LOAD_OR_EJECT_FAILED,
        "Filename is already reserved");
    device->UnreserveFile();
    controller->SetCdbByte(4, 0x03);
    EXPECT_CALL(*controller, Status);
    Dispatch(*device, START_STOP);
    EXPECT_EQ(GOOD, controller->GetStatus());
    EXPECT_EQ("filename", device->GetFilename());
}

TEST(StorageDeviceTest, Eject)
{
    MockStorageDevice device;

    device.SetReady(false);
    device.SetRemovable(false);
    device.SetLocked(false);
    EXPECT_FALSE(device.Eject(false));

    device.SetRemovable(true);
    EXPECT_FALSE(device.Eject(false));

    device.SetReady(true);
    device.SetLocked(true);
    EXPECT_FALSE(device.Eject(false));

    device.SetReady(true);
    device.SetLocked(false);
    EXPECT_TRUE(device.Eject(false));

    device.SetReady(true);
    EXPECT_TRUE(device.Eject(true));
}

TEST(StorageDeviceTest, MediumChanged)
{
    MockStorageDevice device;

    EXPECT_FALSE(device.IsMediumChanged());

    device.SetMediumChanged(true);
    EXPECT_TRUE(device.IsMediumChanged());

    device.SetMediumChanged(false);
    EXPECT_FALSE(device.IsMediumChanged());
}

TEST(StorageDeviceTest, ConfiguredBlockSize)
{
    MockStorageDevice device;

    EXPECT_TRUE(device.SetConfiguredBlockSize(512));
    EXPECT_EQ(512U, device.GetConfiguredBlockSize());

    EXPECT_FALSE(device.SetConfiguredBlockSize(4));
    EXPECT_EQ(512U, device.GetConfiguredBlockSize());

    EXPECT_FALSE(device.SetConfiguredBlockSize(1234));
    EXPECT_EQ(512U, device.GetConfiguredBlockSize());
}

TEST(StorageDeviceTest, SetGetBlockSize)
{
    MockStorageDevice device;

    device.SetBlockSize(4096);
    EXPECT_EQ(4096U, device.GetBlockSize());
}

TEST(StorageDeviceTest, ValidateBlockSize)
{
    MockStorageDevice device;

    EXPECT_FALSE(device.ValidateBlockSize(0));
    EXPECT_FALSE(device.ValidateBlockSize(4));
    EXPECT_FALSE(device.ValidateBlockSize(7));
    EXPECT_TRUE(device.ValidateBlockSize(512));
    EXPECT_FALSE(device.ValidateBlockSize(131072));
}

TEST(StorageDeviceTest, ReserveUnreserveFile)
{
    MockStorageDevice device1;
    MockStorageDevice device2;

    device1.SetFilename("");
    EXPECT_FALSE(device1.ReserveFile());
    device1.SetFilename("filename1");
    EXPECT_TRUE(device1.ReserveFile());
    EXPECT_FALSE(device1.ReserveFile());
    device2.SetFilename("filename1");
    EXPECT_FALSE(device2.ReserveFile());
    device2.SetFilename("filename2");
    EXPECT_TRUE(device2.ReserveFile());
    device1.UnreserveFile();
    EXPECT_TRUE(device1.GetFilename().empty());
    device2.UnreserveFile();
    EXPECT_TRUE(device2.GetFilename().empty());
}

TEST(StorageDeviceTest, GetIdsForReservedFile)
{
    constexpr int ID = 1;
    constexpr int LUN = 0;
    auto bus = make_shared<MockBus>();
    ControllerFactory controller_factory;
    MockAbstractController controller(ID);
    auto device = make_shared<MockScsiHd>(LUN, false);
    device->SetFilename("filename");
    StorageDevice::SetReservedFiles( { });

    EXPECT_TRUE(controller_factory.AttachToController(*bus, ID, device));

    const auto [id1, lun1] = StorageDevice::GetIdsForReservedFile("filename");
    EXPECT_EQ(-1, id1);
    EXPECT_EQ(-1, lun1);

    device->ReserveFile();
    const auto [id2, lun2] = StorageDevice::GetIdsForReservedFile("filename");
    EXPECT_EQ(ID, id2);
    EXPECT_EQ(LUN, lun2);

    device->UnreserveFile();
    const auto [id3, lun3] = StorageDevice::GetIdsForReservedFile("filename");
    EXPECT_EQ(-1, id3);
    EXPECT_EQ(-1, lun3);
}

TEST(StorageDeviceTest, GetSetReservedFiles)
{
    constexpr int ID = 1;
    constexpr int LUN = 0;
    auto bus = make_shared<MockBus>();
    ControllerFactory controller_factory;
    MockAbstractController controller(ID);
    auto device = make_shared<MockScsiHd>(LUN, false);
    device->SetFilename("filename");

    EXPECT_TRUE(controller_factory.AttachToController(*bus, ID, device));

    device->ReserveFile();

    const auto &reserved_files = StorageDevice::GetReservedFiles();
    const size_t count = reserved_files.size();
    EXPECT_FALSE(reserved_files.empty());
    EXPECT_TRUE(reserved_files.contains("filename"));

    StorageDevice::SetReservedFiles(reserved_files);
    EXPECT_EQ(count, reserved_files.size());
    EXPECT_TRUE(reserved_files.contains("filename"));
}

TEST(StorageDeviceTest, BlockCount)
{
    MockStorageDevice device;

    device.SetBlockCount(0x1234567887654321);
    EXPECT_EQ(0x1234567887654321U, device.GetBlockCount());
}

TEST(StorageDeviceTest, GetSupportedBlockSizes)
{
    MockStorageDevice device;

    const auto &sizes = device.GetSupportedBlockSizes();
    EXPECT_EQ(5U, sizes.size());
    EXPECT_TRUE(sizes.contains(256));
    EXPECT_TRUE(sizes.contains(512));
    EXPECT_TRUE(sizes.contains(1024));
    EXPECT_TRUE(sizes.contains(2048));
    EXPECT_TRUE(sizes.contains(4096));
}

TEST(StorageDeviceTest, ChangeBlockSize)
{
    MockStorageDevice device;

    device.ChangeBlockSize(1024);
    EXPECT_EQ(1024U, device.GetBlockSize());

    EXPECT_THROW(device.ChangeBlockSize(513), ScsiException);
    EXPECT_EQ(1024U, device.GetBlockSize());

    device.ChangeBlockSize(512);
    EXPECT_EQ(512U, device.GetBlockSize());
}

TEST(StorageDeviceTest, ModeSelect)
{
    MockStorageDevice device;

    EXPECT_NO_THROW(device.ModeSelect( { }, { }, 0));
}

TEST(StorageDeviceTest, EvaluateBlockDescriptors)
{
    MockStorageDevice device;

    EXPECT_THAT([&] {device.EvaluateBlockDescriptors(MODE_SELECT_6, {}, 512);},
        Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
            Property(&ScsiException::GetAsc, PARAMETER_LIST_LENGTH_ERROR))));

    EXPECT_THAT([&] {device.EvaluateBlockDescriptors(MODE_SELECT_6,
                CreateParameters("00:00:00:ff:00:00:00:00:00:00:08:00"), 512);},
        Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
            Property(&ScsiException::GetAsc, PARAMETER_LIST_LENGTH_ERROR))));

    EXPECT_THAT([&] {device.EvaluateBlockDescriptors(MODE_SELECT_10, {}, 512);},
        Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
            Property(&ScsiException::GetAsc, PARAMETER_LIST_LENGTH_ERROR))));

    EXPECT_THAT([&] {device.EvaluateBlockDescriptors(MODE_SELECT_10,
                CreateParameters("00:00:00:00:00:00:00:ff:00:08:00:00:00:00:00:00"), 512);},
        Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
            Property(&ScsiException::GetAsc, PARAMETER_LIST_LENGTH_ERROR))));

    pair<int, int> result;

    result = device.EvaluateBlockDescriptors(MODE_SELECT_6,
        CreateParameters("00:00:00:04:00:00:00:00:00:00:08:00"), 512);
    EXPECT_EQ(8, result.first);
    EXPECT_EQ(2048, result.second);

    result = device.EvaluateBlockDescriptors(MODE_SELECT_6,
        CreateParameters("00:00:00:04:00:00:00:00:00:00:08:04"), result.second);
    EXPECT_EQ(8, result.first);
    EXPECT_EQ(2052, result.second);

    result = device.EvaluateBlockDescriptors(MODE_SELECT_10,
        CreateParameters("00:00:00:00:00:00:00:08:00:08:00:00:00:00:04:00"), result.second);
    EXPECT_EQ(16, result.first);
    EXPECT_EQ(1024, result.second);

    result = device.EvaluateBlockDescriptors(MODE_SELECT_10,
        CreateParameters("00:00:00:00:00:00:00:08:00:08:00:00:00:00:03:fc"), result.second);
    EXPECT_EQ(16, result.first);
    EXPECT_EQ(1020, result.second);
}

TEST(StorageDeviceTest, VerifyBlockSizeChange)
{
    MockStorageDevice device;
    device.SetBlockSize(512);

    EXPECT_EQ(512U, device.VerifyBlockSizeChange(512, false));

    EXPECT_EQ(1024U, device.VerifyBlockSizeChange(1024, true));

    EXPECT_THAT([&] {device.VerifyBlockSizeChange(2048, false);}, Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
        Property(&ScsiException::GetAsc, INVALID_FIELD_IN_PARAMETER_LIST))));

    EXPECT_THAT([&] {device.VerifyBlockSizeChange(0, false);}, Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
        Property(&ScsiException::GetAsc, INVALID_FIELD_IN_PARAMETER_LIST))));
    EXPECT_THAT([&] {device.VerifyBlockSizeChange(513, false);}, Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
        Property(&ScsiException::GetAsc, INVALID_FIELD_IN_PARAMETER_LIST))));
    EXPECT_THAT([&] {device.VerifyBlockSizeChange(0, true);}, Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
        Property(&ScsiException::GetAsc, INVALID_FIELD_IN_PARAMETER_LIST))));
    EXPECT_THAT([&] {device.VerifyBlockSizeChange(513, true);}, Throws<ScsiException>(AllOf(
                Property(&ScsiException::GetSenseKey, ILLEGAL_REQUEST),
        Property(&ScsiException::GetAsc, INVALID_FIELD_IN_PARAMETER_LIST))));
}

TEST(StorageDeviceTest, ModeSense6)
{
    auto [controller, device] = CreateStorageDevice();

    // Drive must be ready in order to return all data
    device->SetReady(true);

    controller->SetCdbByte(2, 0x00);
    // ALLOCATION LENGTH, block descriptor only
    controller->SetCdbByte(4, 12);
    device->SetBlockSize(1024);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(11, controller->GetBuffer()[0]) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[3]) << "Wrong block descriptor length";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 8)) << "Wrong block size";

    // Changeable values
    controller->SetCdbByte(2, 0x40);
    // ALLOCATION LENGTH, block descriptor only
    controller->SetCdbByte(4, 12);
    device->SetBlockSize(1024);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(11, controller->GetBuffer()[0]) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[3]) << "Wrong block descriptor length";
    EXPECT_EQ(0x0000ffffU, GetInt32(controller->GetBuffer(), 8)) << "Wrong changeable block size";

    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    device->SetBlockCount(0x00000001);
    device->SetBlockSize(1024);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(47, controller->GetBuffer()[0]) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[3]) << "Wrong block descriptor length";
    EXPECT_EQ(0x00000001U, GetInt32(controller->GetBuffer(), 4)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 8)) << "Wrong block size";

    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    device->SetBlockCount(0xffffffff);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(47, controller->GetBuffer()[0]) << "Wrong mode data length";
    EXPECT_EQ(0xffffffff, GetInt32(controller->GetBuffer(), 4)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 8)) << "Wrong block size";

    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    device->SetBlockCount(0x100000000);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(47, controller->GetBuffer()[0]) << "Wrong mode data length";
    EXPECT_EQ(0xffffffff, GetInt32(controller->GetBuffer(), 4)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 8)) << "Wrong block size";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    // No block descriptor
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(0x00, controller->GetBuffer()[2]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    device->SetReadOnly(false);
    device->SetProtectable(true);
    device->SetProtected(true);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(0x80, controller->GetBuffer()[2]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    device->SetReadOnly(true);
    device->SetProtectable(false);
    device->SetProtected(false);
    Dispatch(*device, MODE_SENSE_6);
    EXPECT_EQ(0x80, controller->GetBuffer()[2]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    controller->SetCdbByte(3, 0x01);
    // ALLOCATION LENGTH
    controller->SetCdbByte(4, 255);
    Dispatch(*device, MODE_SENSE_6, ILLEGAL_REQUEST, INVALID_FIELD_IN_CDB, "Subpages are not supported");
}

TEST(StorageDeviceTest, ModeSense10)
{
    auto [controller, device] = CreateStorageDevice();

    // Drive must be ready in order to return all data
    device->SetReady(true);

    controller->SetCdbByte(2, 0x00);
    // ALLOCATION LENGTH, block descriptor only
    controller->SetCdbByte(4, 12);
    device->SetBlockSize(1024);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(14, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[7]) << "Wrong block descriptor length";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 12)) << "Wrong block size";

    // Changeable values
    controller->SetCdbByte(2, 0x40);
    // ALLOCATION LENGTH, block descriptor only
    controller->SetCdbByte(4, 8);
    device->SetBlockSize(1024);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(14, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[7]) << "Wrong block descriptor length";
    EXPECT_EQ(0x0000ffffU, GetInt32(controller->GetBuffer(), 12)) << "Wrong changeable block size";

    device->SetBlockCount(0x00000001);
    device->SetBlockSize(1024);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(50, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(8, controller->GetBuffer()[7]) << "Wrong block descriptor length";
    EXPECT_EQ(0x00000001U, GetInt32(controller->GetBuffer(), 8)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 12)) << "Wrong block size";

    device->SetBlockCount(0xffffffff);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(50, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(0xffffffff, GetInt32(controller->GetBuffer(), 8)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 12)) << "Wrong block size";

    device->SetBlockCount(0x100000000);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(50, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(0xffffffff, GetInt32(controller->GetBuffer(), 8)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 12)) << "Wrong block size";

    // LLBAA
    controller->SetCdbByte(1, 0x10);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(58, GetInt16(controller->GetBuffer(), 0)) << "Wrong mode data length";
    EXPECT_EQ(0x100000000U, GetInt64(controller->GetBuffer(), 8)) << "Wrong block count";
    EXPECT_EQ(1024U, GetInt32(controller->GetBuffer(), 20)) << "Wrong block size";
    EXPECT_EQ(0x01, controller->GetBuffer()[4]) << "LLBAA is not set";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(0x00, controller->GetBuffer()[3]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    device->SetReadOnly(false);
    device->SetProtectable(true);
    device->SetProtected(true);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(0x80, controller->GetBuffer()[3]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    device->SetReadOnly(true);
    device->SetProtectable(false);
    device->SetProtected(false);
    Dispatch(*device, MODE_SENSE_10);
    EXPECT_EQ(0x80, controller->GetBuffer()[3]) << "Wrong device-specific parameter";

    // No block descriptor
    controller->SetCdbByte(1, 0x08);
    controller->SetCdbByte(2, 0x3f);
    controller->SetCdbByte(3, 0x01);
    // ALLOCATION LENGTH
    controller->SetCdbByte(8, 255);
    Dispatch(*device, MODE_SENSE_10, ILLEGAL_REQUEST, INVALID_FIELD_IN_CDB, "Subpages are not supported");
}

TEST(StorageDeviceTest, GetStatistics)
{
    MockStorageDevice device;

    auto statistics = device.GetStatistics();
    EXPECT_EQ(2U, statistics.size());
    EXPECT_EQ("block_read_count", statistics[0].key());
    EXPECT_EQ(0U, statistics[0].value());
    EXPECT_EQ("block_write_count", statistics[1].key());
    EXPECT_EQ(0U, statistics[1].value());

    device.UpdateReadCount(1);
    device.UpdateWriteCount(2);
    statistics = device.GetStatistics();
    EXPECT_EQ(2U, statistics.size());
    EXPECT_EQ("block_read_count", statistics[0].key());
    EXPECT_EQ(1U, statistics[0].value());
    EXPECT_EQ("block_write_count", statistics[1].key());
    EXPECT_EQ(2U, statistics[1].value());
}
