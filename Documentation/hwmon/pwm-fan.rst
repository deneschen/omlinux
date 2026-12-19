Kernel driver pwm-fan
=====================

This driver enables the use of a PWM module to drive a fan. It uses the
generic PWM interface thus it is hardware independent. It can be used on
many SoCs, as long as the SoC supplies a PWM line driver that exposes
the generic PWM API.

Author: Kamil Debski <k.debski@samsung.com>

Description
-----------

The driver implements a simple interface for driving a fan connected to
a PWM output. It uses the generic PWM interface, thus it can be used with
a range of SoCs. The driver exposes the fan to the user space through
the hwmon's sysfs interface.

The fan rotation speed returned via the optional 'fan1_input' is extrapolated
from the sampled interrupts from the tachometer signal within 1 second.

Sysfs entries
-------------

=============== === =======================================================
pwm1            RW  Duty cycle, 0 (stopped) to 255 (full speed). A write
                    switches the fan to manual control (pwm1_enable = 1).
pwm1_enable     RW  Fan speed control method:

                    - 0: no speed control, the fan runs at full speed
                    - 1: manual control, the duty cycle is set through pwm1
                    - 2: automatic control by the thermal framework; the
                      duty cycle follows the "cooling-levels" state that
                      the thermal governor requests

                    The default is 2 when the device tree node has
                    "cooling-levels", otherwise 1. In modes 0 and 1 the
                    driver records the state that the thermal governor
                    requests and applies it when 2 is written.
fan1_input      RO  Fan speed in RPM (only with a tachometer interrupt).
=============== === =======================================================
