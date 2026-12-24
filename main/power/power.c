#include "TPS546.h"
#include "TPS53667.h"
#include "thermal.h"
#include "INA260.h"

#include "global_state.h"
#include "device_config.h"
#include "power.h"

void Power_get_output(GlobalState * GLOBAL_STATE, float * power_out, float * current_out)
{
    float cur_val = 0.0f;
    float pow_val = 0.0f;

    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        float iout = TPS546_get_iout();
        float vout = TPS546_get_vout();
        cur_val = iout * 1000.0f;
        // The power reading from the TPS546 is only it's output power. So the rest of the Bitaxe power is not accounted for.
        pow_val   = vout * iout;
        pow_val  += GLOBAL_STATE->DEVICE_CONFIG.family.power_offset;  // Add offset for the rest of the Bitaxe power. TODO: this better.
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        cur_val = TPS53667_get_iout() * 1000.0f;
        // Measured at the regulator input, unlike the TPS546
        pow_val = TPS53667_get_pin() + GLOBAL_STATE->DEVICE_CONFIG.family.power_offset;
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.INA260) {
        cur_val = INA260_read_current();
        pow_val = INA260_read_power() / 1000.0f;
    }

    *current_out = cur_val;
    *power_out   = pow_val;
}

float Power_get_input_voltage(GlobalState * GLOBAL_STATE)
{
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        return TPS546_get_vin() * 1000.0;
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        return TPS53667_get_vin() * 1000.0;
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.INA260) {
        return INA260_read_voltage();
    }
    
    return 0.0;
}

float Power_get_vreg_temp(GlobalState * GLOBAL_STATE)
{
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        return TPS546_get_temperature();
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        return Thermal_get_vr_temp();
    }

    return 0.0;
}
