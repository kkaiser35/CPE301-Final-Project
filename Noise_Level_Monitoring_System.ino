// CPE 301 Final Project
// Kobe Kaiser

// LED pins
#define OFF_LED     (1 << 1)  // D23 - White LED
#define IDLE_LED    (1 << 3)  // D25 - Green LED
#define ACTIVE_LED  (1 << 5)  // D27 - Yellow LED
#define ERROR_LED   (1 << 7)  // D29 - Red LED
#define WARNING_LED (1 << 6)  // D31 - Blue LED

// Button pins
#define ON_BUTTON    (1 << 4) // D2
#define OFF_BUTTON   (1 << 1) // D52
#define RESET_BUTTON (1 << 3) // D50

// LCD pins
#define LCD_RS (1 << 0)       // D49
#define LCD_E  (1 << 2)       // D47
#define LCD_D4 (1 << 6)       // D43
#define LCD_D5 (1 << 0)       // D41
#define LCD_D6 (1 << 2)       // D39
#define LCD_D7 (1 << 0)       // D37

#define RTC_ADDRESS 0x68

enum State {OFF, IDLE, ACTIVE, ERROR};

State currentState = OFF;
volatile bool onPressed = false;

unsigned int noiseLevel = 0;
unsigned int sensorMin = 0;
unsigned int sensorMax = 0;

const unsigned int threshold = 5;

int faultCount = 0;
int quietCount = 0;

unsigned long lastDisplay = 0;
unsigned long lastWarning = 0;
unsigned long lastLog = 0;

bool previousOff = false;
bool previousReset = false;


// ==================== INTERRUPT ====================
ISR(INT4_vect) {
    onPressed = true;
}

// ==================== TIMER ====================
// Wait using Timer1
void wait_us(unsigned int us) {
    unsigned int start = TCNT1;
    while ((unsigned int)(TCNT1 - start) < us * 2);
}

void wait_ms(unsigned int ms) {
    for (unsigned int i = 0; i < ms; i++) {
        wait_us(1000);
    }
}

// ==================== ADC ====================
unsigned int ADC_read() {
    ADCSRA |= (1 << ADSC);
    while (ADCSRA & (1 << ADSC));
    return ADC;
}

// ==================== UART ====================
void UART_send(char data) {
    while (!(UCSR0A & (1 << UDRE0)));
    UDR0 = data;
}

void UART_print(const char* message) {
    for (int i = 0; message[i] != '\0'; i++) {
        UART_send(message[i]);
    }
}


// ==================== LCD ====================
// Send 4 bits to the LCD
void LCD_send4Bits(unsigned char data) {
    PORTL &= ~LCD_D4;
    PORTG &= ~(LCD_D5 | LCD_D6);
    PORTC &= ~LCD_D7;

    if (data & 0x01) PORTL |= LCD_D4;
    if (data & 0x02) PORTG |= LCD_D5;
    if (data & 0x04) PORTG |= LCD_D6;
    if (data & 0x08) PORTC |= LCD_D7;

    PORTL |= LCD_E;
    wait_us(1);
    PORTL &= ~LCD_E;
    wait_us(50);
}

// Send a command or character to the LCD
void LCD_write(unsigned char data, bool character) {
    if (character) PORTL |= LCD_RS;
    else PORTL &= ~LCD_RS;

    // Send upper 4 bits and lower 4 bits
    LCD_send4Bits(data >> 4);
    LCD_send4Bits(data & 0x0F);

    if (!character && (data == 0x01 || data == 0x02)) {
        wait_ms(2);
    }
}

void LCD_print(const char* message) {
    for (int i = 0; message[i] != '\0'; i++) {
        LCD_write(message[i], true);
    }
}

// ==================== NUMBER CONVERSION ====================
// Print a number to the LCD or Serial Monitor
void printNumber(unsigned int number, bool lcd) {
    unsigned int place = 10000;

    // Skip leading zeros
    while (place > 1 && number < place) place /= 10;

    while (place > 0) {
        char digit = '0' + number / place;

        if (lcd) LCD_write(digit, true);
        else UART_send(digit);

        number %= place;
        place /= 10;
    }
}

// ==================== RTC ====================
// Perform an I2C operation
bool TWI_operation(unsigned char control, unsigned char status) {
    TWCR = control | (1 << TWINT) | (1 << TWEN);
    unsigned long start = millis();

    while (!(TWCR & (1 << TWINT))) {
        if (millis() - start >= 25) return false;
    }

    return (TWSR & 0xF8) == status;
}

// Send data over I2C
bool TWI_write(unsigned char data, unsigned char status) {
    TWDR = data;
    return TWI_operation(0, status);
}

// Print the current RTC time
void RTC_timestamp() {
    unsigned char time[3];

    // Start communication and select RTC register 0
    bool success =
        TWI_operation(1 << TWSTA, 0x08) &&
        TWI_write(RTC_ADDRESS << 1, 0x18) &&
        TWI_write(0x00, 0x28) &&
        TWI_operation(1 << TWSTA, 0x10) &&
        TWI_write((RTC_ADDRESS << 1) | 1, 0x40);

    // Read seconds, minutes, and hours
    for (int i = 0; i < 3 && success; i++) {
        if (i < 2) success = TWI_operation(1 << TWEA, 0x50);
        else success = TWI_operation(0, 0x58);

        if (success) time[i] = TWDR;
    }

    // Stop I2C communication
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    unsigned long start = millis();

    while (TWCR & (1 << TWSTO)) {
        if (millis() - start >= 25) {
            TWCR = 0;
            TWCR = (1 << TWEN);
            break;
        }
    }

    if (!success || (time[0] & 0x80)) {
        UART_print("[RTC Error] ");
        return;
    }

    // Convert RTC values from BCD to decimal
    int seconds = ((time[0] & 0x70) >> 4) * 10
                  + (time[0] & 0x0F);

    int minutes = ((time[1] & 0x70) >> 4) * 10
                  + (time[1] & 0x0F);

    int hours;

    // Check if RTC is using 12-hour or 24-hour format
    if (time[2] & 0x40) {
        hours = ((time[2] & 0x10) >> 4) * 10
                + (time[2] & 0x0F);
        hours %= 12;

        if (time[2] & 0x20) hours += 12;
    } else {
        hours = ((time[2] & 0x30) >> 4) * 10
                + (time[2] & 0x0F);
    }

    // Print timestamp
    UART_send('[');

    if (hours < 10) UART_send('0');
    printNumber(hours, false);
    UART_send(':');

    if (minutes < 10) UART_send('0');
    printNumber(minutes, false);
    UART_send(':');

    if (seconds < 10) UART_send('0');
    printNumber(seconds, false);

    UART_print("] ");
}

// ==================== DISPLAY ====================
void updateDisplay() {
    LCD_write(0x01, false);

    if (currentState == OFF) {
        LCD_print("System OFF");
    } else if (currentState == ERROR) {
        LCD_print("State: ERROR");
        LCD_write(0xC0, false);
        LCD_print("Sensor Fault");
    } else {
        if (currentState == IDLE) LCD_print("State: IDLE");
        else LCD_print("State: ACTIVE");

        LCD_write(0xC0, false);
        LCD_print("Noise: ");
        printNumber(noiseLevel, true);
    }

    lastDisplay = millis();
}

// ==================== STATE MACHINE ====================
void changeState(State newState) {
    State previousState = currentState;
    currentState = newState;

    // Turn off all LEDs
    PORTA &= ~(OFF_LED | IDLE_LED | ACTIVE_LED | ERROR_LED);
    PORTC &= ~WARNING_LED;

    quietCount = 0;

    RTC_timestamp();

    if (currentState == OFF) {
        PORTA |= OFF_LED;
        noiseLevel = 0;
        faultCount = 0;
        UART_print("System OFF\r\n");

    } else if (currentState == IDLE) {
        PORTA |= IDLE_LED;
        UART_print("System IDLE\r\n");

    } else if (currentState == ACTIVE) {
        PORTA |= ACTIVE_LED;
        PORTC |= WARNING_LED;
        lastWarning = millis();

        UART_print("System ACTIVE\r\n");
        RTC_timestamp();
        UART_print("Warning LED ON\r\n");

    } else if (currentState == ERROR) {
        PORTA |= ERROR_LED;

        UART_print("System ERROR\r\n");
        RTC_timestamp();
        UART_print("Sensor Fault\r\n");
    }

    if (previousState == ACTIVE && currentState != ACTIVE) {
        RTC_timestamp();
        UART_print("Warning LED OFF\r\n");
    }

    updateDisplay();
}

// ==================== SETUP ====================
void setup() {
    // Configure LED outputs
    DDRA |= OFF_LED | IDLE_LED | ACTIVE_LED | ERROR_LED;
    DDRC |= WARNING_LED;
    PORTA &= ~(OFF_LED | IDLE_LED | ACTIVE_LED | ERROR_LED);
    PORTC &= ~WARNING_LED;

    // Configure button inputs with pull-up resistors
    DDRE &= ~ON_BUTTON;
    PORTE |= ON_BUTTON;
    DDRB &= ~(OFF_BUTTON | RESET_BUTTON);
    PORTB |= OFF_BUTTON | RESET_BUTTON;

    // Configure sound sensor input (A0)
    DDRF &= ~(1 << 0);
    PORTF &= ~(1 << 0);

    // Configure Timer1 with prescaler 8
    TCCR1A = 0;
    TCCR1B = (1 << CS11);
    TCNT1 = 0;

    // Configure ADC
    ADMUX = (1 << REFS0);
    ADCSRA = (1 << ADEN) | (1 << ADPS2) |
             (1 << ADPS1) | (1 << ADPS0);
    ADCSRB = 0;

    // Configure UART for 9600 baud
    UCSR0A = 0;
    UBRR0H = 0;
    UBRR0L = 103;
    UCSR0B = (1 << TXEN0);
    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);

    // Configure LCD output pins
    DDRL |= LCD_RS | LCD_E | LCD_D4;
    DDRG |= LCD_D5 | LCD_D6;
    DDRC |= LCD_D7;
    PORTL &= ~(LCD_RS | LCD_E);

    // Initialize LCD in 4-bit mode
    wait_ms(50);
    LCD_send4Bits(0x03);
    wait_ms(5);
    LCD_send4Bits(0x03);
    wait_us(150);
    LCD_send4Bits(0x03);
    wait_us(150);
    LCD_send4Bits(0x02);

    LCD_write(0x28, false);
    LCD_write(0x0C, false);
    LCD_write(0x06, false);
    LCD_write(0x01, false);

    // Configure I2C for RTC
    TWSR = 0;
    TWBR = 72;
    TWCR = (1 << TWEN);

    // Configure ON button interrupt
    EICRB &= ~(1 << ISC40);
    EICRB |= (1 << ISC41);
    EIFR = (1 << INTF4);
    EIMSK |= (1 << INT4);
    sei();

    // Start in OFF state
    changeState(OFF);
}


// ==================== MAIN LOOP ====================
void loop() {
    // Read buttons
    bool offPressed = !(PINB & OFF_BUTTON);
    bool resetPressed = !(PINB & RESET_BUTTON);
    bool startPressed;

    cli();
    startPressed = onPressed;
    onPressed = false;
    sei();

    // OFF button
    if (offPressed) {
        if (!previousOff) {
            wait_ms(50);

            if (!(PINB & OFF_BUTTON)) {
                if (currentState != OFF) changeState(OFF);
                previousOff = true;
            }
        }

        previousReset = resetPressed;
        return;
    }

    previousOff = false;

    // RESET button
    if (resetPressed && !previousReset) {
        wait_ms(50);

        if (!(PINB & RESET_BUTTON)) {
            noiseLevel = 0;
            sensorMin = 0;
            sensorMax = 0;
            faultCount = 0;
            quietCount = 0;
            lastLog = millis();

            changeState(IDLE);
            RTC_timestamp();
            UART_print("System RESET\r\n");
        }
    }

    previousReset = resetPressed;

    // ON button
    if (startPressed && currentState == OFF) {
        wait_ms(50);

        if (!(PINE & ON_BUTTON) && (PINB & OFF_BUTTON)) {
            changeState(IDLE);
        }
    }

    // Do not monitor in OFF or ERROR
    if (currentState == OFF || currentState == ERROR) return;

    // Read sound sensor for 50 milliseconds
    sensorMin = 1023;
    sensorMax = 0;
    unsigned long start = millis();

    while (millis() - start < 50) {
        unsigned int value = ADC_read();

        if (value < sensorMin) sensorMin = value;
        if (value > sensorMax) sensorMax = value;
    }

    // Calculate noise level
    noiseLevel = sensorMax - sensorMin;

    // Check for sensor faults
    if (sensorMax <= 2 || sensorMin >= 1021) faultCount++;
    else faultCount = 0;

    if (faultCount >= 10) {
        changeState(ERROR);
        return;
    }

    // IDLE state
    if (currentState == IDLE) {
        if (noiseLevel > threshold) {
            changeState(ACTIVE);
            RTC_timestamp();
            UART_print("Noise Level: ");
            printNumber(noiseLevel, false);
            UART_print("\r\n");
        }
    }

    // ACTIVE state
    else if (currentState == ACTIVE) {
        if (noiseLevel <= threshold) quietCount++;
        else quietCount = 0;

        // Return to IDLE after about 1 second of quiet
        if (quietCount >= 20) changeState(IDLE);
    }

    // Flash warning LED every 250 milliseconds
    if (currentState == ACTIVE) {
        if (millis() - lastWarning >= 250) {
            PORTC ^= WARNING_LED;
            lastWarning = millis();
        }
    }

    // Update LCD every minute in IDLE
    if (currentState == IDLE) {
        if (millis() - lastDisplay >= 60000UL) {
            updateDisplay();
        }
    }

    // Update LCD every second in ACTIVE
    else if (currentState == ACTIVE) {
        if (millis() - lastDisplay >= 1000) {
            updateDisplay();
        }
    }

    // Print noise level every second
    if (millis() - lastLog >= 1000) {
        lastLog = millis();
        RTC_timestamp();
        UART_print("Noise Level: ");
        printNumber(noiseLevel, false);
        UART_print("\r\n");
    }
}