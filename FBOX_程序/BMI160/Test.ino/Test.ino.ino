
#include <Wire.h>

#define SDA_PIN 2
#define SCL_PIN 1
#define BMI160_ADDR 0x69

// 读取 BMI160 寄存器
bool readReg(uint8_t reg, uint8_t *data, uint8_t len) {
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(reg);

  if (Wire.endTransmission(false) != 0) {
    return false;
  }

  uint8_t received = Wire.requestFrom(BMI160_ADDR, len);

  if (received != len) {
    while (Wire.available()) Wire.read();
    return false;
  }

  for (uint8_t i = 0; i < len; i++) {
    data[i] = Wire.read();
  }
  return true;
}

// 写入 BMI160 寄存器
bool writeReg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

uint8_t readByte(uint8_t reg) {
  uint8_t value = 0;
  if (!readReg(reg, &value, 1)) {
    return 0xFF;
  }
  return value;
}

int16_t makeInt16(uint8_t low, uint8_t high) {
  return (int16_t)(((uint16_t)high << 8) | low);
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);

  Serial.println("\n=== BMI160 hardware test ===");

  // 1. 检查 I2C 是否有应答
  Wire.beginTransmission(BMI160_ADDR);
  if (Wire.endTransmission() != 0) {
    Serial.println("FAIL: BMI160 I2C no ACK");
    Serial.println("Check power, GND, SDA/SCL and address.");
    return;
  }
  Serial.println("PASS: I2C ACK");

  // 2. 检查芯片 ID
  uint8_t id = readByte(0x00);
  Serial.print("CHIP_ID = 0x");
  Serial.println(id, HEX);

  if (id != 0xD1) {
    Serial.println("FAIL: unexpected CHIP_ID");
    Serial.println("Stop test and check wiring/address/module.");
    return;
  }
  Serial.println("PASS: CHIP_ID");

  // 3. 软件复位
  if (!writeReg(0x7E, 0xB6)) {
    Serial.println("FAIL: reset command write");
    return;
  }
  delay(300);

  // 4. 检查复位后的内部错误
  uint8_t err = readByte(0x02);
  Serial.print("ERR_REG after reset = 0x");
  Serial.println(err, HEX);

  if (err == 0xFF) {
    Serial.println("FAIL: cannot read ERR_REG");
    return;
  }

  if (err & 0x01) {
    Serial.println("WARNING: fatal_err=1; hardware may be faulty.");
  } else {
    Serial.println("PASS: fatal_err=0");
  }

  // 5. 配置陀螺仪和加速度计
  // 陀螺仪：100 Hz，默认带宽配置，±2000 dps
  writeReg(0x42, 0x28);
  writeReg(0x43, 0x00);

  // 加速度计：100 Hz，±2 g
  writeReg(0x40, 0x28);
  writeReg(0x41, 0x03);
  delay(50);

  // 6. 依次启动加速度计和陀螺仪
  writeReg(0x7E, 0x11);
  delay(100);

  writeReg(0x7E, 0x15);
  delay(500);

  Serial.print("ACC_CONF = 0x");
  Serial.println(readByte(0x40), HEX);

  Serial.print("GYR_CONF = 0x");
  Serial.println(readByte(0x42), HEX);

  Serial.print("PMU_STATUS = 0x");
  Serial.println(readByte(0x03), HEX);

  Serial.println("Now keep sensor still, then rotate it.");
}

void loop() {
  uint8_t data[12];

  // 从陀螺仪 X 轴数据开始连续读取 12 字节
  if (!readReg(0x0C, data, 12)) {
    Serial.println("FAIL: sensor data read");
    delay(1000);
    return;
  }

  int16_t gx = makeInt16(data[0], data[1]);
  int16_t gy = makeInt16(data[2], data[3]);
  int16_t gz = makeInt16(data[4], data[5]);

  // 0x12 起为加速度计数据
  int16_t ax = makeInt16(data[6], data[7]);
  int16_t ay = makeInt16(data[8], data[9]);
  int16_t az = makeInt16(data[10], data[11]);

  uint8_t status = readByte(0x1B);
  uint8_t err = readByte(0x02);

  Serial.print("GYR: ");
  Serial.print(gx); Serial.print(", ");
  Serial.print(gy); Serial.print(", ");
  Serial.print(gz);

  Serial.print(" | ACC: ");
  Serial.print(ax); Serial.print(", ");
  Serial.print(ay); Serial.print(", ");
  Serial.print(az);

  Serial.print(" | STATUS=0x");
  Serial.print(status, HEX);

  Serial.print(" ERR=0x");
  Serial.println(err, HEX);

  delay(500);
}
