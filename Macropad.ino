
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDConsumerControl.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ==========================================
// PIN CONFIGURATION
// ==========================================

// OLED
#define OLED_SDA 13
#define OLED_SCL 14
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_ADDRESS 0x3C

// Physical buttons
#define BTN1 4
#define BTN2 5
#define BTN3 6

// Rotary encoder
#define SW  16
#define DT  17
#define CLK 18

// RGB animation settings
#define RGB_BRIGHTNESS 40
#define RGB_SPEED 20

Adafruit_SSD1306 display(
    SCREEN_WIDTH,
    SCREEN_HEIGHT,
    &Wire,
    -1
);

// Rotary encoder
int previousCLKState;
volatile int cSite = 0;
volatile bool mod = false;

// Websites
struct site {
    String name;
    String URL;
};

site Sites[] = {
    {"ChatGPT", "https://chatgpt.com"},
    {"Claude", "https://claude.ai"},
    {"Gemini", "https://gemini.google.com"}
};

const int siteCount = sizeof(Sites) / sizeof(Sites[0]);

// USB HID
USBHIDKeyboard Keyboard;
USBHIDConsumerControl ConsumerControl;

// FreeRTOS queue
QueueHandle_t bq;

// HID action identifiers
#define ACTION_COPY       100
#define ACTION_PASTE      110
#define ACTION_WEBSITE    120
#define ACTION_SELECT_ALL 130
#define ACTION_ZOOM_IN    140
#define ACTION_ZOOM_OUT   150
#define ACTION_VOL_UP       2
#define ACTION_VOL_DOWN     3

// Button states
int previousButtonState1 = HIGH;
int previousButtonState2 = HIGH;
int previousButtonState3 = HIGH;


// ==========================================
// TASK 1: ROTARY ENCODER
// ==========================================

void rotary(void *parameter) {

    int currentCLKState;
    int action;

    previousCLKState = digitalRead(CLK);

    while (1) {

        currentCLKState = digitalRead(CLK);

        if (previousCLKState == HIGH &&
            currentCLKState == LOW) {

            bool clockwise = digitalRead(DT) == HIGH;

            if (mod) {

                // MOD: volume control
                action = clockwise
                    ? ACTION_VOL_UP
                    : ACTION_VOL_DOWN;

                xQueueSend(bq, &action, 0);

            } else {

                // NORMAL: website selection
                if (clockwise) {

                    cSite++;

                    if (cSite >= siteCount) {
                        cSite = 0;
                    }

                } else {

                    cSite--;

                    if (cSite < 0) {
                        cSite = siteCount - 1;
                    }
                }
            }
        }

        previousCLKState = currentCLKState;

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}


// ==========================================
// TASK 2: OLED HANDLER
// ==========================================

void oled(void *parameter) {

    // Main text animation
    int x = 0;
    int direction = 1;

    // MOD indicator animation
    int modX = 0;
    int modDirection = 1;

    int previousSite = -1;
    bool previousMod = false;

    unsigned long lastVerticalShift = 0;
    int verticalOffset = 0;

    while (1) {

        int selectedSite = cSite;
        bool currentMod = mod;

        // Select displayed text
        const char* mainText = currentMod
            ? "VOLUME"
            : Sites[selectedSite].name.c_str();

        // Measure main text
        int16_t x1, y1;
        uint16_t textWidth, textHeight;

        display.setTextSize(2);
        display.setTextWrap(false);

        display.getTextBounds(
            mainText, 0, 0,
            &x1, &y1,
            &textWidth, &textHeight
        );

        // Measure MOD indicator
        int16_t mx1, my1;
        uint16_t modWidth, modHeight;

        display.setTextSize(1);

        display.getTextBounds(
            "MOD", 0, 0,
            &mx1, &my1,
            &modWidth, &modHeight
        );

        // Reset animations when mode or site changes
        if (selectedSite != previousSite ||
            currentMod != previousMod) {

            x = 0;
            direction = 1;

            modX = 0;
            modDirection = 1;

            previousSite = selectedSite;
            previousMod = currentMod;
        }

        // Main text movement
        int maxX = SCREEN_WIDTH - textWidth;

        if (maxX < 0) maxX = 0;

        x += direction;

        if (x >= maxX) {
            x = maxX;
            direction = -1;
        }

        if (x <= 0) {
            x = 0;
            direction = 1;
        }

        // MOD indicator movement
        int maxModX = SCREEN_WIDTH - modWidth;

        if (currentMod) {

            modX += modDirection;

            if (modX >= maxModX) {
                modX = maxModX;
                modDirection = -1;
            }

            if (modX <= 0) {
                modX = 0;
                modDirection = 1;
            }
        }

        // Vertical anti-burn-in movement
        if (millis() - lastVerticalShift >= 15000) {

            verticalOffset += 2;

            if (verticalOffset > 4) {
                verticalOffset = 0;
            }

            lastVerticalShift = millis();
        }

        // Clear OLED
        display.clearDisplay();
        display.setTextColor(SSD1306_WHITE);
        display.setTextWrap(false);

        // MOD indicator
        if (currentMod) {

            display.setTextSize(1);
            display.setCursor(modX, 4);
            display.print("MOD");
        }

        // Main animated text
        display.setTextSize(2);
        display.setCursor(x, 24 + verticalOffset);
        display.print(mainText);

        // Bottom button labels
        display.setTextSize(1);

        if (currentMod) {

            display.setCursor(0, 54);
            display.print("ALL");

            display.setCursor(43, 54);
            display.print("ZOOM+");

            display.setCursor(98, 54);
            display.print("ZOOM-");

        } else {

            display.setCursor(0, 54);
            display.print("OPEN");

            display.setCursor(43, 54);
            display.print("COPY");

            display.setCursor(98, 54);
            display.print("PASTE");
        }

        display.display();

        vTaskDelay(pdMS_TO_TICKS(40));
    }
}


// ==========================================
// KEYBOARD SHORTCUT HELPER
// ==========================================

void ctrlShortcut(char key) {

    Keyboard.press(KEY_LEFT_CTRL);
    Keyboard.press(key);

    vTaskDelay(pdMS_TO_TICKS(10));

    Keyboard.releaseAll();
}


// ==========================================
// TASK 3: USB HID HANDLER
// ==========================================

void toggle(void *parameter) {

    int button;

    while (1) {

        if (xQueueReceive(
            bq, &button, portMAX_DELAY
        ) == pdPASS) {

            switch (button) {

                case ACTION_COPY:

                    // CTRL + C
                    ctrlShortcut('c');
                    break;


                case ACTION_PASTE:

                    // CTRL + V
                    ctrlShortcut('v');
                    break;


                case ACTION_SELECT_ALL:

                    // CTRL + A
                    ctrlShortcut('a');
                    break;


                case ACTION_ZOOM_IN:

                    // CTRL + =
                    ctrlShortcut('=');
                    break;


                case ACTION_ZOOM_OUT:

                    // CTRL + -
                    ctrlShortcut('-');
                    break;


                case ACTION_VOL_UP:

                    ConsumerControl.press(
                        CONSUMER_CONTROL_VOLUME_INCREMENT
                    );

                    vTaskDelay(pdMS_TO_TICKS(10));

                    ConsumerControl.release();
                    break;


                case ACTION_VOL_DOWN:

                    ConsumerControl.press(
                        CONSUMER_CONTROL_VOLUME_DECREMENT
                    );

                    vTaskDelay(pdMS_TO_TICKS(10));

                    ConsumerControl.release();
                    break;


                case ACTION_WEBSITE:

                    // Windows + R
                    Keyboard.press(KEY_LEFT_GUI);
                    Keyboard.press('r');

                    vTaskDelay(pdMS_TO_TICKS(10));

                    Keyboard.releaseAll();

                    vTaskDelay(pdMS_TO_TICKS(10));

                    // Open selected website
                    Keyboard.print(Sites[cSite].URL);

                    Keyboard.press(KEY_RETURN);

                    vTaskDelay(pdMS_TO_TICKS(50));

                    Keyboard.releaseAll();
                    break;
            }
        }
    }
}


// ==========================================
// TASK 4: BUTTON HANDLER
// ==========================================

void b(void *parameter) {

    int button;
    int previousSWState = HIGH;

    while (1) {

        // Encoder push button: toggle MOD
        int currentSWState = digitalRead(SW);

        if (previousSWState == HIGH &&
            currentSWState == LOW) {

            vTaskDelay(pdMS_TO_TICKS(40));

            if (digitalRead(SW) == LOW) {

                mod = !mod;

                Serial.print("Mod: ");
                Serial.println(mod);
            }
        }

        previousSWState = currentSWState;


        // GPIO 4: Open website / Select all
        int currentButtonState1 = digitalRead(BTN1);

        if (previousButtonState1 == HIGH &&
            currentButtonState1 == LOW) {

            button = mod
                ? ACTION_SELECT_ALL
                : ACTION_WEBSITE;

            xQueueSend(bq, &button, 0);
        }

        previousButtonState1 = currentButtonState1;


        // GPIO 5: Copy / Zoom in
        int currentButtonState2 = digitalRead(BTN2);

        if (previousButtonState2 == HIGH &&
            currentButtonState2 == LOW) {

            button = mod
                ? ACTION_ZOOM_IN
                : ACTION_COPY;

            xQueueSend(bq, &button, 0);
        }

        previousButtonState2 = currentButtonState2;


        // GPIO 6: Paste / Zoom out
        int currentButtonState3 = digitalRead(BTN3);

        if (previousButtonState3 == HIGH &&
            currentButtonState3 == LOW) {

            button = mod
                ? ACTION_ZOOM_OUT
                : ACTION_PASTE;

            xQueueSend(bq, &button, 0);
        }

        previousButtonState3 = currentButtonState3;

        vTaskDelay(pdMS_TO_TICKS(5));
    }
}


// ==========================================
// TASK 5: RGB LED - LOWEST PRIORITY
// ==========================================

void rgbTask(void *parameter) {

#ifdef RGB_BUILTIN

    const int brightness = RGB_BRIGHTNESS;
    const int speed = RGB_SPEED;

    while (1) {

        // Red to yellow
        for (int i = 0; i <= brightness; i++) {

            rgbLedWrite(RGB_BUILTIN, brightness, i, 0);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }

        // Yellow to green
        for (int i = brightness; i >= 0; i--) {

            rgbLedWrite(RGB_BUILTIN, i, brightness, 0);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }

        // Green to cyan
        for (int i = 0; i <= brightness; i++) {

            rgbLedWrite(RGB_BUILTIN, 0, brightness, i);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }

        // Cyan to blue
        for (int i = brightness; i >= 0; i--) {

            rgbLedWrite(RGB_BUILTIN, 0, i, brightness);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }

        // Blue to magenta
        for (int i = 0; i <= brightness; i++) {

            rgbLedWrite(RGB_BUILTIN, i, 0, brightness);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }

        // Magenta to red
        for (int i = brightness; i >= 0; i--) {

            rgbLedWrite(RGB_BUILTIN, brightness, 0, i);

            vTaskDelay(pdMS_TO_TICKS(speed));
        }
    }

#else

    Serial.println("Onboard RGB LED not defined");
    vTaskDelete(NULL);

#endif
}


// ==========================================
// SETUP
// ==========================================

void setup() {

    Serial.begin(115200);

    // Physical buttons
    pinMode(BTN1, INPUT_PULLUP);
    pinMode(BTN2, INPUT_PULLUP);
    pinMode(BTN3, INPUT_PULLUP);

    // Rotary encoder
    pinMode(CLK, INPUT_PULLUP);
    pinMode(DT, INPUT_PULLUP);
    pinMode(SW, INPUT_PULLUP);

    // USB HID initialisation
    Keyboard.begin();
    ConsumerControl.begin();
    USB.begin();

    // OLED initialisation
    Wire.begin(OLED_SDA, OLED_SCL);

    if (!display.begin(
        SSD1306_SWITCHCAPVCC,
        OLED_ADDRESS,
        true,
        false
    )) {

        Serial.println("OLED initialisation failed!");

        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    display.clearDisplay();
    display.display();

    Serial.println("OLED initialised!");

    // Create FreeRTOS queue
    bq = xQueueCreate(20, sizeof(int));

    if (bq == NULL) {

        Serial.println("Queue creation failed!");
        return;
    }

    // ======================================
    // CREATE FREERTOS TASKS
    // ======================================

    // Functional tasks: Priority 1
    xTaskCreate(b,       "Button", 2048, NULL, 2, NULL);
    xTaskCreate(toggle,  "HID",    2048, NULL, 2, NULL);
    xTaskCreate(rotary,  "Rotary", 2048, NULL, 1, NULL);
    xTaskCreate(oled,    "OLED",   4096, NULL, 1, NULL);

    // Decorative task: Lowest priority 0
    xTaskCreate(rgbTask, "RGB",    2048, NULL, 0, NULL);

    Serial.println("All tasks started!");
}


// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

    // Allow lower-priority tasks to execute
    vTaskDelay(pdMS_TO_TICKS(1000));
}
