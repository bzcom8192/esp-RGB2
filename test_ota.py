import asyncio
import sys
import time
from pathlib import Path
from bleak import BleakScanner, BleakClient

# -------------------------------------------------------------------
# Configuration
# -------------------------------------------------------------------
DEVICE_NAME = "LED-Strip-01"
DEVICE_ID = 1

WRITE_CHAR_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
NOTIFY_CHAR_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

OTA_START = 0x80
OTA_DATA  = 0x81
OTA_END   = 0x82
OTA_ABORT = 0x83

CHUNK_SIZE = 236

# -------------------------------------------------------------------
# Modbus CRC16
# -------------------------------------------------------------------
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

# -------------------------------------------------------------------
# Frame builders
# -------------------------------------------------------------------
def build_ota_start(size: int) -> bytes:
    frame = bytes([DEVICE_ID, OTA_START])
    frame += size.to_bytes(4, 'big')
    crc = calculate_crc16(frame)
    frame += crc.to_bytes(2, 'big')
    return bytes([len(frame)]) + frame

def build_ota_data(data: bytes) -> bytes:
    frame = bytes([DEVICE_ID, OTA_DATA])
    frame += data
    crc = calculate_crc16(frame)
    frame += crc.to_bytes(2, 'big')
    return bytes([len(frame)]) + frame

def build_ota_end() -> bytes:
    frame = bytes([DEVICE_ID, OTA_END])
    crc = calculate_crc16(frame)
    frame += crc.to_bytes(2, 'big')
    return bytes([len(frame)]) + frame

def build_ota_abort() -> bytes:
    frame = bytes([DEVICE_ID, OTA_ABORT])
    crc = calculate_crc16(frame)
    frame += crc.to_bytes(2, 'big')
    return bytes([len(frame)]) + frame

def parse_response(response: bytearray):
    if len(response) < 9:
        return None, None
    func = response[2]
    data_val = (response[5] << 8) | response[6]
    return func, data_val

# -------------------------------------------------------------------
# Main OTA Logic
# -------------------------------------------------------------------
async def main(firmware_path: str):
    print(f"🔍 กำลังสแกนหาอุปกรณ์ชื่อ {DEVICE_NAME}...")
    device = await BleakScanner.find_device_by_name(DEVICE_NAME)
    if device is None:
        print(f"❌ ไม่พบอุปกรณ์ {DEVICE_NAME}!")
        return

    print(f"✅ พบอุปกรณ์ที่ MAC: {device.address}")

    firmware_file = Path(firmware_path)
    if not firmware_file.exists():
        print(f"❌ ไม่พบไฟล์: {firmware_path}")
        return

    firmware_data = firmware_file.read_bytes()
    firmware_size = len(firmware_data)
    print(f"📦 ไฟล์ firmware: {firmware_file.name} ({firmware_size:,} bytes)")

    ack_event = asyncio.Event()
    last_response = bytearray()
    ota_error = False

    def notification_handler(sender, data):
        nonlocal last_response, ota_error
        last_response = bytearray(data)
        if len(data) >= 3:
            func = data[2]
            if func in [OTA_START, OTA_DATA, OTA_END, OTA_ABORT]:
                # Check if it's an error response
                if len(data) >= 7:
                    d = (data[5] << 8) | data[6]
                    if func == OTA_DATA and d == 0:
                        ota_error = True
                ack_event.set()

    async with BleakClient(device.address) as client:
        print("✅ เชื่อมต่อสำเร็จ!")
        await client.start_notify(NOTIFY_CHAR_UUID, notification_handler)
        await asyncio.sleep(0.5)

        # -------------------------------------------------------------------
        # Step 1: OTA_START (รอ ACK)
        # -------------------------------------------------------------------
        print(f"\n{'='*60}")
        print(f"🚀 Step 1: Sending OTA_START (size={firmware_size})...")
        await client.write_gatt_char(WRITE_CHAR_UUID, build_ota_start(firmware_size), response=False)

        try:
            await asyncio.wait_for(ack_event.wait(), timeout=5.0)
            ack_event.clear()
        except asyncio.TimeoutError:
            print("❌ Timeout: ไม่ได้รับ ACK จาก OTA_START")
            return

        func, data_val = parse_response(last_response)
        if func == OTA_START and data_val == 1:
            print(f"   ✅ OTA_START สำเร็จ! ESP32 พร้อมรับข้อมูล")
        else:
            print(f"   ❌ OTA_START ล้มเหลว (func={func}, data={data_val})")
            print("   💡 เฟิร์มแวร์หลัง 0.1.1 รับเฉพาะอัปเดตที่ลงลายเซ็นจากแอป สคริปต์นี้ใช้ได้กับ 0.1.1 หรือเก่ากว่า")
            return

        await asyncio.sleep(0.1)

        # -------------------------------------------------------------------
        # Step 2: OTA_DATA (ส่งแบบ fire-and-forget)
        # -------------------------------------------------------------------
        print(f"\n{'='*60}")
        print(f"📤 Step 2: Sending {CHUNK_SIZE} bytes/chunk (Fast mode)...")
        total_chunks = (firmware_size + CHUNK_SIZE - 1) // CHUNK_SIZE
        bytes_sent = 0
        t0 = time.time()

        for i in range(total_chunks):
            if ota_error:
                print(f"\n❌ ESP32 แจ้ง Error ที่ chunk {i+1}!")
                await client.write_gatt_char(WRITE_CHAR_UUID, build_ota_abort(), response=False)
                return

            start = i * CHUNK_SIZE
            end = min(start + CHUNK_SIZE, firmware_size)
            chunk = firmware_data[start:end]

            await client.write_gatt_char(WRITE_CHAR_UUID, build_ota_data(chunk), response=False)
            bytes_sent += len(chunk)

            # Print progress ทุกๆ 200 chunks
            if (i + 1) % 200 == 0 or i == total_chunks - 1:
                elapsed = time.time() - t0
                speed = bytes_sent / elapsed if elapsed > 0 else 0
                progress = (bytes_sent / firmware_size) * 100
                print(f"   {i+1:5d}/{total_chunks} | {bytes_sent:7d}/{firmware_size} | {progress:5.1f}% | {speed/1024:.0f} KB/s")

            # 🔥 Drain pause: ให้ BLE link ได้หายใจทุก 400 chunks (สำคัญมาก!)
            if (i + 1) % 400 == 0:
                await asyncio.sleep(0.1)

            await asyncio.sleep(0.03)

        elapsed = time.time() - t0
        print(f"   ✅ ส่งข้อมูลครบ {firmware_size:,} bytes ในเวลา {elapsed:.1f}s ({firmware_size/elapsed/1024:.0f} KB/s)")
        await asyncio.sleep(0.5)

                # -------------------------------------------------------------------
        # Step 3: OTA_END (รอ Application-level ACK ผ่าน Notify)
        # -------------------------------------------------------------------
        print(f"\n{'='*60}")
        print(f"🏁 Step 3: Sending OTA_END (waiting for Notify ACK)...")
        await asyncio.sleep(1.5)  # รอ ESP32 drain queue

        ack_event.clear()
        try:
            # 🔥 ใช้ response=False แล้วรอ Notify แทน (clean กว่า)
            await client.write_gatt_char(WRITE_CHAR_UUID, build_ota_end(), response=False)
        except Exception as e:
            print(f"   ❌ BLE Write Error: {e}")
            print("   💡 ESP32 อาจ disconnect ไปแล้ว (OTA อาจสำเร็จแล้ว)")

        # รอ Application-level ACK ผ่าน Notify (ESP32 จะ reboot หลังส่ง ACK)
        try:
            await asyncio.wait_for(ack_event.wait(), timeout=3.0)
            func, data_val = parse_response(last_response)
            print(f"   📥 Notify ACK: func=0x{func:02X}, data={data_val}")
            if func == OTA_END and data_val == 1:
                print("   ✅ OTA สำเร็จ! ESP32 กำลัง reboot...")
            elif func == OTA_END and data_val == 0:
                print("   ❌ ESP32 แจ้งว่า OTA ล้มเหลว (firmware verification fail)")
        except asyncio.TimeoutError:
            # Timeout ไม่ได้แปลว่าล้มเหลว — ESP32 อาจ reboot ก่อนที่ Notify จะมาถึง
            print("   ⚠️ ไม่ได้รับ Notify ACK ภายใน 3 วินาที")
            print("   💡 ตรวจสอบ Serial Monitor ว่าบอร์ด reboot + Boot ใหม่สำเร็จหรือไม่")

        print(f"\n{'='*60}")
        print("✅ จบกระบวนการ!")

if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: python test_ota.py <firmware.bin>")
        print("Example: python test_ota.py .pio/build/esp32-c3-supermini/firmware.bin")
        sys.exit(1)

    asyncio.run(main(sys.argv[1]))