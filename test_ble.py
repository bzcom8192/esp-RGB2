import asyncio
from bleak import BleakScanner, BleakClient

DEVICE_NAME = "LED-Strip-01"
DEVICE_ID = 1  # เปลี่ยนจาก 111 เป็น 1 ตามที่ ESP32 คาดหวัง
WRITE_CHAR_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
NOTIFY_CHAR_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

# Modbus CRC16 calculation
def calculate_crc16(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 0x0001:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return ((crc & 0xFF) << 8) | ((crc >> 8) & 0xFF)

# Build Modbus frame with length prefix
def build_frame(device_id: int, func: int, *args) -> bytes:
    # Build Modbus frame (without CRC)
    frame = bytes([device_id, func])
    for a in args:
        if isinstance(a, int):
            frame += a.to_bytes(2, 'big')
        else:
            frame += a

    # Calculate CRC
    crc = calculate_crc16(frame)
    frame += crc.to_bytes(2, 'big')

    # Add length prefix
    length = len(frame)
    return bytes([length]) + frame

# Command builders
def read_hold_reg(start: int, qty: int) -> bytes:
    return build_frame(DEVICE_ID, 0x03, start, qty)

def read_input_reg(start: int, qty: int) -> bytes:
    return build_frame(DEVICE_ID, 0x04, start, qty)

def write_single_reg(addr: int, data: int) -> bytes:
    return build_frame(DEVICE_ID, 0x06, addr, data)

def ping() -> bytes:
    return build_frame(DEVICE_ID, 0xFE, 0xFFFF)

async def main():
    print(f"กำลังสแกนหาอุปกรณ์ชื่อ {DEVICE_NAME}...")
    device = await BleakScanner.find_device_by_name(DEVICE_NAME)

    if device is None:
        print(f"ไม่พบอุปกรณ์ {DEVICE_NAME}!")
        return

    print(f"พบอุปกรณ์ที่ MAC: {device.address}")

    async with BleakClient(device.address) as client:
        print("เชื่อมต่อสำเร็จ!")

        # Subscribe to notifications
        def notification_handler(sender, data):
            print(f"📥 Received {len(data)} bytes: {data.hex()}")

        await client.start_notify(NOTIFY_CHAR_UUID, notification_handler)
        print("เปิดรับ Notifications แล้ว")
        await asyncio.sleep(0.5)

        # Test 1: PING
        print("\n🔵 ทดสอบ PING...")
        frame = ping()
        print(f"   ส่ง: {frame.hex()}")
        await client.write_gatt_char(WRITE_CHAR_UUID, frame, response=False)
        await asyncio.sleep(1)

        # Test 2: Read Holding Registers (0-15)
        print("\n🔵 อ่าน Holding Registers (0-15)...")
        frame = read_hold_reg(0, 16)
        print(f"   ส่ง: {frame.hex()}")
        await client.write_gatt_char(WRITE_CHAR_UUID, frame, response=False)
        await asyncio.sleep(1)

        # Test 3: Read Input Registers (0-7)
        print("\n อ่าน Input Registers (0-7)...")
        frame = read_input_reg(0, 8)
        print(f"   ส่ง: {frame.hex()}")
        await client.write_gatt_char(WRITE_CHAR_UUID, frame, response=False)
        await asyncio.sleep(1)

        # Test 4: Write brightness = 128 (50%)
        print("\n🔵 ปรับความสว่างเป็น 128 (50%)...")
        frame = write_single_reg(6, 128)
        print(f"   ส่ง: {frame.hex()}")
        await client.write_gatt_char(WRITE_CHAR_UUID, frame, response=False)
        await asyncio.sleep(1)

        print("\n✅ ทดสอบเสร็จสิ้น! ตรวจสอบ Serial Monitor และไฟ LED ได้เลย")

if __name__ == "__main__":
    asyncio.run(main())