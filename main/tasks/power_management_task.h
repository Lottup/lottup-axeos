#ifndef POWER_MANAGEMENT_TASK_H_
#define POWER_MANAGEMENT_TASK_H_

// Safety checks judge the fans from this speed (%): below it a fan may stall
#define GUARD_FAN_MIN_PERC 50

typedef struct GlobalState GlobalState;

typedef struct
{
    float fan_perc;
    uint16_t fan_rpm;
    uint16_t fan2_rpm;
    float chip_temp_avg;
    float chip_temp2_avg;
    float vr_temp;
    float voltage;
    float frequency_value;
    float actual_frequency;    
    float expected_hashrate;
    float power;
    float current;
    float core_voltage;
} PowerManagementModule;

void POWER_MANAGEMENT_init_frequency(GlobalState * GLOBAL_STATE);

// Stops mining and turns the ASICs off until the next restart
void POWER_MANAGEMENT_fault(GlobalState * GLOBAL_STATE, const char * reason);

void POWER_MANAGEMENT_task(void * pvParameters);

#endif
