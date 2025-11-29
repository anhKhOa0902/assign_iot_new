#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>  // Cần thêm thư viện này
#include <DHT.h>

#define DHTPIN 6  
#define DHTTYPE DHT11
#define SOIL_MOISTURE_PIN 1  // A0 tương ứng với GPIO1
#define LIGHT_SENSOR_PIN 3

#define SOIL_DRY 0     // Giá trị khi khô hoàn toàn
#define SOIL_WET 2048   // Giá trị khi ẩm hoàn toàn

#define PUMP_PIN 8
// Đặt kênh WiFi giống với master
#define WIFI_CHANNEL 6// Điều chỉnh thành kênh giống với master (kiểm tra log của master)

DHT dht(DHTPIN, DHTTYPE);
//cc:ba:97:0d:e2:90
uint8_t broadcastAddress[] = {0xCC, 0xBA, 0x97, 0x0D, 0xE2, 0x90};  // Master MAC

typedef struct sensor_data {
  float temperature;
  float humidity;
  int soilMoisture;
  int lightLevel;
  bool pumpState;     // Thêm trạng thái máy bơm vào cấu trúc dữ liệu
  uint8_t deviceId;   // ID của thiết bị (Slave 1)
} sensor_data;

// Cấu trúc dữ liệu cho lệnh điều khiển máy bơm
typedef struct pump_command {
  bool pumpState;
} pump_command;
pump_command pumpCmd;
sensor_data myData;
unsigned long lastStatusTime = 0;
SemaphoreHandle_t dataMutex;

esp_now_peer_info_t peerInfo;
bool pumpState = false;

void sendStatus(); 
void sendStatus() {
  sensor_data statusData;
  
  // Sao chép dữ liệu hiện tại để gửi
  if (xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
    memcpy(&statusData, &myData, sizeof(sensor_data));
    xSemaphoreGive(dataMutex);
  }
  
  esp_err_t result = esp_now_send(broadcastAddress, (uint8_t *)&statusData, sizeof(statusData));
  if (result == ESP_OK) {
    Serial.println("Status sent successfully");
  } else {
    Serial.println("Error sending status data");
  }
}
void OnDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
  Serial.print("\r\nLast Packet Send Status:\t");
  Serial.println(status == ESP_NOW_SEND_SUCCESS ? "Delivery Success" : "Delivery Fail");
}

// Callback khi nhận lệnh từ Master
void OnDataRecv(const uint8_t *mac, const uint8_t *incomingData, int len) {
  // ✅ LOG CHI TIẾT
  Serial.println("\n========== DATA RECEIVED ==========");
  Serial.printf("From MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  Serial.printf("Data length: %d bytes\n", len);
  Serial.printf("Expected length: %d bytes\n", sizeof(pump_command));
  
  // Kiểm tra xem có phải từ Master không
  bool isFromMaster = true;
  for (int i = 0; i < 6; i++) {
    if (mac[i] != broadcastAddress[i]) {
      isFromMaster = false;
      break;
    }
  }
  Serial.printf("Is from Master: %s\n", isFromMaster ? "YES" : "NO");
  
  if (len == sizeof(pump_command)) {
    memcpy(&pumpCmd, incomingData, sizeof(pump_command));
    Serial.printf("✅ Pump command: %s\n", pumpCmd.pumpState ? "ON" : "OFF");
    
    pumpState = pumpCmd.pumpState;
    digitalWrite(PUMP_PIN, pumpState ? HIGH : LOW);
    
    Serial.printf("✅ Pump GPIO set to: %s\n", pumpState ? "HIGH" : "LOW");
    
    if (xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
      myData.pumpState = pumpState;
      xSemaphoreGive(dataMutex);
      Serial.println("✅ State updated, sending status...");
      sendStatus();
    } else {
      Serial.println("❌ Failed to take mutex!");
    }
  } else {
    Serial.println("❌ WRONG DATA SIZE - COMMAND IGNORED!");
  }
  Serial.println("===================================\n");
}
// Task đọc cảm biến và cập nhật dữ liệu
void taskReadSensors(void *pvParameters) {
  (void)pvParameters;
  
  while (1) {
    float temp = dht.readTemperature();
    float hum = dht.readHumidity();
    
    // Đọc giá trị cảm biến ánh sáng
    int rawLightLevel = analogRead(LIGHT_SENSOR_PIN);
    // Chuyển đổi giá trị ánh sáng thành phần trăm (0-100%)
    int lightLevelPercent = map(rawLightLevel, 0, 4095, 0, 100);
    // Đọc giá trị cảm biến độ ẩm đất
    int rawSoilMoisture = analogRead(SOIL_MOISTURE_PIN);
    
   

// Ngược lại thứ tự map để độ ẩm cao tương ứng với phần trăm cao
  int soilMoisturePercent = map(rawSoilMoisture, SOIL_DRY, SOIL_WET, 0, 100);
  // int  sensorValuePercent = map(rawSoilMoisture, 0, 1023, SOIL_DRY, SOIL_WET);
  

    if (isnan(temp) || isnan(hum)) {
      Serial.println("Failed to read from DHT11 sensor!");
    } else {
      // Cập nhật dữ liệu an toàn với mutex
      if (xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
        myData.temperature = temp;
        myData.humidity = hum;
        myData.soilMoisture = soilMoisturePercent;
        myData.lightLevel = lightLevelPercent; 
        myData.pumpState = pumpState;    // Cập nhật trạng thái máy bơm
        myData.deviceId = 1;             // ID cho Slave 1
        xSemaphoreGive(dataMutex);
      }
      
      Serial.print("Temperature: ");
      Serial.print(temp);
      Serial.print(" °C, Humidity: ");
      Serial.print(hum);
      Serial.print(" %, Soil Moisture: ");
      Serial.print(soilMoisturePercent);
      Serial.println(" %");
      Serial.print(" %, Light Level: ");
      Serial.print(lightLevelPercent);
       Serial.print(" %, Pump State: ");
      Serial.println(pumpState ? "ON" : "OFF");
    }
    
    vTaskDelay(2000 / portTICK_PERIOD_MS);  // Đọc mỗi 2 giây
  }
}


// Task gửi dữ liệu qua ESP-NOW
void taskSendData(void *pvParameters) {
  (void)pvParameters;
  
  while (1) {
    // Kiểm tra kênh hiện tại
    int curChannel = WiFi.channel();
    if (curChannel != WIFI_CHANNEL) {
      Serial.printf("Resetting channel from %d to %d\n", curChannel, WIFI_CHANNEL);
      esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
      vTaskDelay(100 / portTICK_PERIOD_MS);
    }
    
    // Gửi dữ liệu đến Master
    sendStatus();
    // struct_message dataToSend;
    
    // // Lấy dữ liệu mới nhất
    // if (xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
    //   memcpy(&dataToSend, &myData, sizeof(struct_message));
    //   xSemaphoreGive(dataMutex);
    // }

    // // Kiểm tra kênh hiện tại
    // int curChannel = WiFi.channel();
    // if (curChannel != WIFI_CHANNEL) {
    //   Serial.printf("Resetting channel from %d to %d\n", curChannel, WIFI_CHANNEL);
    //   esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
    //   vTaskDelay(100 / portTICK_PERIOD_MS);
    // }
    
    // // Gửi dữ liệu đến Master
    // esp_err_t result = esp_now_send(broadcastAddress, (uint8_t *)&dataToSend, sizeof(dataToSend));
    // if (result == ESP_OK) {
    //   Serial.println("Sent with success\n");
    // } else {
    //   Serial.println("Error sending the data");
    // }
    
    vTaskDelay(4000 / portTICK_PERIOD_MS);  // Gửi mỗi 4 giây
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("Slave ESP32 Starting with FreeRTOS...");
  // Cấu hình WiFi ở chế độ Station
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  // In MAC Address của Slave để xác nhận
  Serial.print("Slave MAC Address: ");
  Serial.println(WiFi.macAddress());
// Cấu hình chân máy bơm
  pinMode(PUMP_PIN, OUTPUT);
  digitalWrite(PUMP_PIN, LOW); // Tắt máy bơm lúc khởi động
 
  dht.begin();
  Serial.println("DHT11 initialized");
  
  // Cấu hình pin cảm biến độ ẩm đất, ánh sáng
  pinMode(SOIL_MOISTURE_PIN, INPUT);
  pinMode(LIGHT_SENSOR_PIN, INPUT);
  // Tạo mutex để bảo vệ dữ liệu chia sẻ
  dataMutex = xSemaphoreCreateMutex();
  if (dataMutex == NULL) {
      Serial.println("ERROR: Failed to create data mutex!");
      // Thử lại
      dataMutex = xSemaphoreCreateMutex();
    }
  // Khởi tạo dữ liệu
  myData.temperature = 0.0;
  myData.humidity = 0.0;
  myData.soilMoisture = 0;
  myData.lightLevel = 0;
  myData.pumpState = false;
  myData.deviceId = 1;  // ID thiết bị cho Slave 1
  
  // Serial.print);
  // Quan trọng: Đặt kênh WiFi trước khi khởi tạo ESP-NOW
  esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  delay(100);
  
  Serial.print("Operating on WiFi channel: ");
  Serial.println(WiFi.channel());


 // Khởi tạo ESP-NOW
  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }
  Serial.println("ESP-NOW initialized");

  // Đăng ký callback khi gửi dữ liệu
  esp_now_register_send_cb(OnDataSent);
  esp_now_register_recv_cb(OnDataRecv); // Đăng ký callback nhận lệnh
   // Cấu hình peer (Master)
    // uint8_t masterAddress[] = {0xCC, 0xBA, 0x97, 0x0D, 0xE2, 0x90};
  esp_now_peer_info_t peerInfo;
  memset(&peerInfo, 0, sizeof(esp_now_peer_info_t)); // Zero out the structure
  memcpy(peerInfo.peer_addr, broadcastAddress, 6);
  // memcpy(peerInfo.peer_addr, masterAddress, 6);
  peerInfo.channel = WIFI_CHANNEL;  // Đặt kênh cố định
  peerInfo.encrypt = false;
  
   // Thêm peer vào danh sách
  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("Failed to add peer");
    // Thử xóa và thêm lại
    esp_now_del_peer(broadcastAddress);
    if (esp_now_add_peer(&peerInfo) != ESP_OK) {
      Serial.println("Second attempt to add peer failed too");
      return;
    } else {
      Serial.println("Master peer added on second attempt");
    }
  } else {
    Serial.println("Master peer added successfully");
  }
  
  // Tạo các task
  xTaskCreate(taskReadSensors, "ReadSensors", 4096, NULL, 2, NULL);
  xTaskCreate(taskSendData, "SendData", 4096, NULL, 1, NULL);
  
  // Gửi trạng thái ban đầu
  sendStatus();

  // Xóa task setup
  vTaskDelete(NULL);
}

void loop() {
  // Không sử dụng khi dùng FreeRTOS
}