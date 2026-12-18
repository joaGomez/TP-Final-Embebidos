#include "card.h"
#include "hal/board.h"
#include "mcal/gpio.h"
#include "hardware.h"
#include "hal/IRQN_Ports.h"
#include <string.h>

#define CARD_MAX            80
#define CARD_MAX_CHARS      40
#define SS                  0b01011 // Start Sentinel ';'
#define ES                  0b11111 // End Sentinel '?'
#define FS                  0b01101 // Field Separator '='

// Variables internas
static volatile uint8_t     bitBuffer[CARD_MAX];
static volatile int32_t     bitCount        = 0;
static volatile uint32_t    lastBitTime     = 0;
static volatile bool        receiving       = false;
static volatile bool        cardIsReadyFlag = false;
static volatile bool        firstSSBit      = false;
static bool                 flagES          = false;
static uint32_t             ESIdx           = 0;

static char                 id[8];
static uint32_t             lastCard        = 0;

/* Callbacks inyectados desde App_Init() */
static card_ready_cb_t      onCardReadyCb   = NULL;
static card_get_ticks_cb_t  getTicksCb      = NULL;

// LOCAL FUNCTIONS
static void     processIdData(void);
static uint8_t  get_char_from_bits(uint8_t r);
static uint8_t  make_char(uint8_t value4bits);
static void     cleanBufferAndId(void);
static uint32_t calculateIdNumber(void);
static void     resetCaptureState(uint8_t *pShiftReg, uint8_t *pShiftCount);

// HANDLER DE INTERRUPCIÓN DEL PUERTO
void cardHandler(void);

// ==========================================================
// INIT
// ==========================================================
bool cardInit(card_ready_cb_t on_data_ready_cb, card_get_ticks_cb_t get_ticks_cb)
{
    onCardReadyCb = on_data_ready_cb;       // Callback para notificar a la app que hay una interrupción de Card 
                                            // --> Activa el semáforo para el thread de Task_input

    getTicksCb    = get_ticks_cb;           // Mide el tiempo transcurrido entre flancos mediante callback al reloj del RTOS 
                                            // y reinicia la trama si supera CARD_TIMEOUT_MS

    if (!gpioInit(PIN_CARD_CLOCK) ||
        !gpioInit(PIN_CARD_DATA)  ||
        !gpioInit(PIN_ENABLE_DATA)) {
        return false;
    }

    gpioMode(PIN_CARD_CLOCK, INPUT);
    gpioMode(PIN_CARD_DATA, INPUT);
    gpioMode(PIN_ENABLE_DATA, INPUT);

    gpioPullUp(PIN_CARD_CLOCK);
    gpioPullUp(PIN_ENABLE_DATA);
    gpioPullUp(PIN_CARD_DATA);

    fallingEdgeIRQC(PIN_CARD_CLOCK);
    fallingEdgeIRQC(PIN_ENABLE_DATA);

    cleanFlags(PIN_CARD_CLOCK);
    cleanFlags(PIN_ENABLE_DATA);
    setCallbacks(PC, cardHandler, 0);
    init_nvic(PC);

    return true;
}

static void resetCaptureState(uint8_t *pShiftReg, uint8_t *pShiftCount)
{
    receiving   = false;
    bitCount    = 0;
    firstSSBit  = false;
    flagES      = false;
    ESIdx       = 0;
    lastBitTime = 0;

    if (pShiftReg != NULL)   { *pShiftReg   = 0; }
    if (pShiftCount != NULL) { *pShiftCount = 0; }
}

// ================================================================
// HANDLER DE INTERRUPCIÓN (Ejecutado dentro de PORTC_IRQHandler)
// ================================================================
void cardHandler(void)
{
    static uint8_t shiftReg   = 0;
    static uint8_t shiftCount = 0;

    uint32_t flags = PORTC->ISFR;
    uint32_t now   = (getTicksCb != NULL) ? getTicksCb() : 0u;

    // 1. CARD ENABLE (Flanco de inicio de pasada)
    if (flags & (1u << PIN2NUM(PIN_ENABLE_DATA)))
    {
        cleanFlags(PIN_ENABLE_DATA);

        if (cardIsReadyFlag) {
            return; // No pisar bitBuffer mientras Task_Inputs lo está decodificando
        }

        resetCaptureState(&shiftReg, &shiftCount);
        cleanBufferAndId();

        receiving   = true;
        lastBitTime = now;
        return;
    }

    // 2. CARD CLOCK (Cada bit leído de la banda magnética)
    if (flags & (1u << PIN2NUM(PIN_CARD_CLOCK)))
    {
        cleanFlags(PIN_CARD_CLOCK);

        if (!receiving) {
            return;
        }

        // Verificar si venció el tiempo máximo entre bits consecutivos
        if ((getTicksCb != NULL) && ((now - lastBitTime) > CARD_TIMEOUT_MS)) {
            resetCaptureState(&shiftReg, &shiftCount);
            cleanBufferAndId();
            return;
        }

        lastBitTime = now;
        bool bit = !gpioRead(PIN_CARD_DATA);

        // Shift register de 5 bits para sincronización
        shiftReg = (shiftReg >> 1) | (bit << 4);
        if (shiftCount < 5) {
            shiftCount++;
        }

        // Buscar Start Sentinel (SS)
        if (!firstSSBit)
        {
            if (shiftCount == 5 && shiftReg == SS)
            {
                firstSSBit   = true;
                bitBuffer[0] = shiftReg;
                bitCount     = 5;
            }
            return;
        }

        // Armar caracteres de 5 bits
        uint8_t idx = bitCount / 5;
        uint8_t pos = bitCount % 5;

        if (pos == 0) {
            bitBuffer[idx] = 0;
        }

        bitBuffer[idx] |= (bit << pos);
        bitCount++;

        // Detectar End Sentinel (ES)
        if (pos == 4 && bitBuffer[idx] == ES)
        {
            flagES = true;
            ESIdx  = idx;
        }

        // ES + LRC completados -> Trama lista
        if (flagES && idx > ESIdx + 1)
        {
            resetCaptureState(&shiftReg, &shiftCount);
            cardIsReadyFlag = true;

            // Despertar a Task_Inputs en el RTOS
            if (onCardReadyCb != NULL) {
                onCardReadyCb();
            }
            return;
        }

        // Protección por desborde de trama
        if (bitCount > 200)
        {
            resetCaptureState(&shiftReg, &shiftCount);
            cleanBufferAndId();
            return;
        }
    }
}

// ==========================================================
// PROCESAMIENTO
// ==========================================================

// Encuentra el StartSentinel, el EndSentinel y traduce a los caracteres correspondientes los bits intermedios. Corroborar paridad.
// Setea el string id
static void processIdData(void)
{

    bool SSFound = false;
    uint8_t SSPos = 0;
    uint8_t ESPos = 0;
    uint8_t LRCPos = 0;

    uint8_t i = 0;
    
	//ledToggle(BLUE);
    while ( bitBuffer[i] != ES)
    {
        if (bitBuffer[i] == SS)
        {

            SSFound = true;
            SSPos = i;
        }

        if (SSFound)
        {
            i++; // Sale apuntando a LRC
        }
    }
    ESPos = i;
    LRCPos = ESPos+1;       // LRC viene siempre despues de ES

                                 
    // Corroborar Paridad Horizontal
    i = 1;
    uint8_t count = 0;
                                        
    while ( SSPos+i < ESPos ) {
        count = ((bitBuffer[SSPos+i] >> 0) & 1)
                    + ((bitBuffer[SSPos+i] >> 1) & 1)
                    + ((bitBuffer[SSPos+i] >> 2) & 1)
                    + ((bitBuffer[SSPos+i] >> 3) & 1);

        // printf("Dígito %u: Count = %u, Paridad = %u \n", i,count,bitBuffer[SSPos+i].fields.truchar.bit.b0);
        
        if (!((count % 2 == 0 && ((bitBuffer[SSPos+i] >> 4) & 1) == 1) ||
            (count % 2 != 0 && ((bitBuffer[SSPos+i] >> 4) & 1) == 0))) {
            
            return;         // Detecta error --> Sale de la función
        }
        i++;
    }
    //ledToggle(BLUE);

    // Corroborar Paridad Vertical (LRC) 

    i = 0;
    count = 0;
    uint8_t j = 0;
    //uint8_t lrc = get_char_from_bits(bitBuffer[LRCPos]);

    // LRC tiene una longitud de 4 bits
    while (i < 4) {

        while ((SSPos + j) < LRCPos ) {
            count ^= (bitBuffer[SSPos+j] >> i) & 1;         // Si cuenta numeros pares de 1 --> count = 0, sino count = 1.
            j++;
        }

        if (count != ((bitBuffer[LRCPos] >> i) & 1)) {
            return;                      					// Detecta error --> Sale de la función
        }
        i++;
        j = 0;
        count = 0;
    }


    // Traducir a caracteres
    // Va a agregarlos a id

    uint8_t value4bits;
    for (int j = 0 ; j < sizeof(id)/sizeof(id[0]) ; j++) {
        value4bits = get_char_from_bits(bitBuffer[SSPos+j+1]);
        id[j] = make_char(value4bits);
    }
}

// calcula el char para los chunks de 5 bits por caracter leídos
static uint8_t get_char_from_bits(uint8_t r) {
    uint8_t val = 0;

    val |= ((r >> 0) & 0x01) << 0;  
    val |= ((r >> 1) & 0x01) << 1;  
    val |= ((r >> 2) & 0x01) << 2;  
    val |= ((r >> 3) & 0x01) << 3;

    return val;   // char formado por b1..b4 (4 bits)
}

// Convierte un número de 4 bits en char
static uint8_t make_char(uint8_t value4bits)
{
    // value4 debe estar entre 0 y 9
    if (value4bits > 9)
        return '?';   // error o caracter inválido

    return '0' + value4bits;
}


// Limpia el buffer para la próxima lectura. De esta forma nos aseguramos que no tenga data basura de antes
// Se llama a esta función luego de procesar el id de la tarjeta leída
static void cleanBufferAndId(void) {
    for (int i = 0 ; i < sizeof(bitBuffer)/sizeof(bitBuffer[0]) ; i++) {
        bitBuffer[i] = 0;
    }
    for (int i = 0 ; i < sizeof(id)/sizeof(id[0]) ; i++) {
		id[i] = 0;
	}
}

// Calcula el valor numérico del id leído de la tarjeta
static uint32_t calculateIdNumber(void) {
    uint32_t value = 0;

    for (int i = 0 ; i < 8 ; i++)
    {
        if (id[i] < '0' || id[i] > '9')
        {
            return 0; // error: caracter no numérico
        }

        value = value * 10 + (id[i] - '0');
    }

    return value;
}



// ==========================================================
// API
// ==========================================================

// cardAvailable solo me ayuda si quiero hacer un flujo mas claro y que no dependa solo de datos, sino de estados
// Puedo llamar de una a processCardData(), pero aporta mas claridad, no mucho mas
bool cardAvailable(void) {
    return cardIsReadyFlag;
}

// processCardData tiene acceso desde la App, y permite vincular la app con la 
//función que hace todos los cálculos para procesar el buffer de datos

void processCardData(void) {

	if (cardIsReadyFlag)
    {
        processIdData();
		cardIsReadyFlag = 0;
		lastBitTime = 0;
		bitCount = 0;
		lastCard = calculateIdNumber();     // Actualiza lastCard con el valor de id de la tarjeta procesada
	}
}




uint32_t cardRead(char *pId)
{
	for (int j = 0; j < 8; j++)
	{
		pId[j] = id[j];
	}
	uint32_t cardHolder = lastCard;
	cleanBufferAndId();
	lastCard = 0;
	return cardHolder;              // Devuelve el último Id calculado
}
