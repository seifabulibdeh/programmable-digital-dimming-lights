#include <xc.h>
#define _XTAL_FREQ 4000000UL   // System clock: 4MHz crystal (used by __delay_ms/__delay_us)

// ================= CONFIG BITS =================
// XT oscillator, watchdog OFF, power-up timer ON, brown-out reset ON, low-voltage programming OFF
#pragma config FOSC = XT, WDTE = OFF, PWRTE = ON, BOREN = ON, LVP = OFF
#pragma config CPD = OFF, WRT = OFF, CP = OFF

// ================= LCD WIRING (16x2, 4-bit mode) =================
// RS = RD2, E = RD1, Data lines D4..D7 = RD4..RD7
#define LCD_RS   PORTDbits.RD2
#define LCD_EN   PORTDbits.RD1
#define LCD_D4   PORTDbits.RD4
#define LCD_D5   PORTDbits.RD5
#define LCD_D6   PORTDbits.RD6
#define LCD_D7   PORTDbits.RD7

// ================= ULTRASONIC SENSOR (HC-SR04) =================
// TRIG -> RB0 (output), ECHO -> RB1 (input)
#define TRIG     PORTBbits.RB0
#define ECHO     PORTBbits.RB1

// ================= BUZZER =================
// BUZZ -> RB2 (output)
#define BUZZ     PORTBbits.RB2


// ================= LCD LOW-LEVEL FUNCTIONS =================

// Generate the LCD enable pulse to latch the current nibble
static void lcd_pulse(void){
    LCD_EN = 1; __delay_us(2);
    LCD_EN = 0; __delay_us(50);
}

// Write one 4-bit nibble to D4..D7
static void lcd_write4(unsigned char n){
    LCD_D4 = (n >> 0) & 1;
    LCD_D5 = (n >> 1) & 1;
    LCD_D6 = (n >> 2) & 1;
    LCD_D7 = (n >> 3) & 1;
    lcd_pulse();
}

// Write one full byte to LCD (rs=0 command, rs=1 data)
static void lcd_write(unsigned char rs, unsigned char v){
    LCD_RS = rs;
    lcd_write4(v >> 4);      // high nibble first
    lcd_write4(v & 0x0F);    // then low nibble
}

// Send LCD command
static void lcd_cmd(unsigned char c){
    lcd_write(0, c);
    // Clear display and return home need longer delay
    if(c == 0x01 || c == 0x02) __delay_ms(2);
}

// Send one character to LCD
static void lcd_putc(unsigned char c){
    lcd_write(1, c);
}

// Send a null-terminated string to LCD
static void lcd_puts(const char *s){
    while(*s) lcd_putc((unsigned char)*s++);
}

// Set LCD cursor position (row 0 or 1, col 0..15)
static void lcd_goto(unsigned char row, unsigned char col){
    lcd_cmd((row ? 0xC0 : 0x80) + col);
}

// Initialize LCD in 4-bit, 2-line mode
static void lcd_init(void){
    TRISEbits.PSPMODE = 0;   // Disable Parallel Slave Port (safety)
    TRISD = 0x00;            // PORTD as output for LCD
    PORTD = 0x00;
    LCD_RS = 0; LCD_EN = 0;

    __delay_ms(30);          // LCD power-on delay
    // Standard 4-bit init sequence
    lcd_write4(0x03); __delay_ms(5);
    lcd_write4(0x03); __delay_us(200);
    lcd_write4(0x03); __delay_us(200);
    lcd_write4(0x02);        // Switch to 4-bit mode

    lcd_cmd(0x28); // Function set: 4-bit, 2 lines, 5x8 font
    lcd_cmd(0x0C); // Display ON, cursor OFF
    lcd_cmd(0x06); // Entry mode: increment cursor
    lcd_cmd(0x01); // Clear display
}

// Print an unsigned 16-bit value as 4 digits (0000..9999)
static void lcd_print_u16(unsigned int v){
    lcd_putc((unsigned char)((v/1000)%10 + '0'));
    lcd_putc((unsigned char)((v/100)%10  + '0'));
    lcd_putc((unsigned char)((v/10)%10   + '0'));
    lcd_putc((unsigned char)((v)%10      + '0'));
}

// Print a percentage value as "XYZ%"
static void lcd_print_percent(unsigned int p){
    if(p > 100) p = 100;
    lcd_putc((unsigned char)((p/100) + '0'));
    lcd_putc((unsigned char)(((p/10)%10) + '0'));
    lcd_putc((unsigned char)((p%10) + '0'));
    lcd_putc('%');
}


// ================= ADC (Potentiometer on AN0) =================
// ADC is used as a "maximum brightness" limit for the LED PWM
static void adc_init(void){
    TRISAbits.TRISA0 = 1;    // RA0/AN0 as input
    ADCON1 = 0x80;           // Right-justified result, configure analog pins (per device setting)
    ADCON0 = 0x41;           // Select AN0 + turn ADC ON
    ADCON0bits.ADCS0 = 1;    // ADC clock: Fosc/8 (good for 4MHz)
}

// Read ADC value from AN0 (0..1023)
static unsigned int adc_read_an0(void){
    __delay_us(20);          // Acquisition time
    ADCON0bits.GO_nDONE = 1; // Start conversion
    while(ADCON0bits.GO_nDONE);
    return (((unsigned int)ADRESH << 8) | ADRESL);
}


// ================= PWM (LED on RC2 / CCP1) =================
// CCP1 PWM drives an LED brightness on RC2
static void pwm_init(void){
    TRISCbits.TRISC2 = 0;    // RC2 as output (CCP1)
    PR2 = 249;               // PWM period (with T2 prescaler -> sets PWM frequency)
    CCP1CON = 0x0C;          // CCP1 in PWM mode
    T2CON = 0x05;            // Timer2 ON, prescaler 1:4 (kept as original)
}

// Set PWM duty cycle (10-bit: 0..1023)
static void pwm_set(unsigned int duty){
    if(duty > 1023) duty = 1023;
    CCPR1L = (unsigned char)(duty >> 2); // upper 8 bits
    // lower 2 bits go into CCP1CON<5:4>
    CCP1CON = (unsigned char)((CCP1CON & 0xCF) | ((duty & 0x03) << 4));
}


// ================= ULTRASONIC (HC-SR04) =================
// Timer1 is used to measure ECHO pulse width
static void usonic_init(void){
    TRISBbits.TRISB0 = 0;    // TRIG as output
    TRISBbits.TRISB1 = 1;    // ECHO as input
    TRISBbits.TRISB2 = 0;    // BUZZER as output
    TRIG = 0; BUZZ = 0;
    T1CON = 0x00;            // Timer1 config kept as original (used for timing)
}

// Return distance in cm.
// If timeout happens (no echo), returns 0xFFFF.
static unsigned int usonic_read_cm(void){
    unsigned int t;

    // Send 10us trigger pulse
    TRIG = 0; __delay_us(2);
    TRIG = 1; __delay_us(10);
    TRIG = 0;

    // Start Timer1 and wait for ECHO to go high (start of pulse)
    TMR1H = 0; TMR1L = 0;
    T1CONbits.TMR1ON = 1;

    while(!ECHO){
        // Timeout protection (prevents infinite loop if sensor fails)
        if(((unsigned int)TMR1H<<8 | TMR1L) > 30000U){
            T1CONbits.TMR1ON = 0;
            return 0xFFFF;
        }
    }

    // Measure time while ECHO stays high
    TMR1H = 0; TMR1L = 0;
    while(ECHO){
        if(((unsigned int)TMR1H<<8 | TMR1L) > 30000U){
            T1CONbits.TMR1ON = 0;
            return 0xFFFF;
        }
    }

    // Stop Timer1 and convert microseconds to distance in cm
    T1CONbits.TMR1ON = 0;
    t = ((unsigned int)TMR1H<<8 | TMR1L);

    // Typical conversion: distance_cm ≈ time_us / 58
    return (unsigned int)(t / 58U);
}


// ================= MAIN PROGRAM =================
void main(void){
    // Initialize peripherals
    lcd_init();
    adc_init();
    pwm_init();
    usonic_init();

    // (Not used for logic now, but kept to avoid changing other parts)
    static unsigned char close_armed = 1;

    while(1){
        // Read distance from ultrasonic sensor and potentiometer value
        unsigned int cm  = usonic_read_cm();
        unsigned int pot = adc_read_an0(); // Used as max brightness control (0..1023)

        unsigned int duty = 0;

        // If the car is extremely close (<= 5cm), blink the LED (ON/OFF continuously)
        if(cm != 0xFFFF && cm <= 5){
            pwm_set(1023);     // LED ON (100% brightness)
            __delay_ms(50);
            pwm_set(0);        // LED OFF
            __delay_ms(50);

            duty = 0;          // For LCD percentage and buzzer logic
        }
        else{
            // Re-arm variable kept (original structure)
            close_armed = 1;

            // Map distance (5..50cm) to duty cycle (0..1023) using a faster (quadratic) response:
            // - Closer distance -> higher brightness
            // - Farther distance -> lower brightness
            if(cm == 0xFFFF || cm >= 50) duty = 0;
            else if(cm <= 5) duty = 1023;
            else{
                unsigned int x = (unsigned int)(50U - cm); // range 0..45
                duty = (unsigned int)((unsigned long)x * x * 1023UL / (45UL * 45UL));
            }

            // Apply potentiometer as a maximum brightness limit
            duty = (unsigned int)((unsigned long)duty * pot / 1023UL);
            pwm_set(duty);
        }

        // Convert duty cycle to percentage for display (0..100%)
        unsigned int pct = (unsigned int)(duty * 100UL / 1023UL);

        // Buzzer turns ON if brightness percentage is >= 60%
        BUZZ = (pct >= 60) ? 1 : 0;

        // ================= LCD DISPLAY LOGIC (ONLY TEXT CHANGES) =================
        // Priority 1: Very close (0..5cm)
        if(cm != 0xFFFF && cm <= 5){
            lcd_goto(0,0);
            lcd_puts("CAR TOO CLOSE   "); // pad spaces to clear old characters
            lcd_goto(1,0);
            lcd_puts("STOP !!!        ");
        }
        // Priority 2: Caution zone (6..15cm)
        else if(cm != 0xFFFF && cm >= 6 && cm <= 15){
            lcd_goto(0,0);
            lcd_puts("CAUTION         ");
            lcd_goto(1,0);
            lcd_puts("SLOW DOWN       ");
        }
        // Normal display when distance is safe or sensor timeout
        else{
            lcd_goto(0,0);
            lcd_puts("Dist:");
            if(cm == 0xFFFF) lcd_puts(" ----cm ");
            else { lcd_putc(' '); lcd_print_u16(cm); lcd_puts("cm "); }

            lcd_goto(1,0);
            lcd_puts("Bright:");
            lcd_print_percent(pct);
            lcd_puts("   ");
        }
        // =======================================================================

        __delay_ms(120); // Main update rate
    }
}
