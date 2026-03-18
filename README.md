# Embedded Control System for PI E727

## Overview
This project implements an embedded control system that transmits control words from a PC to a piezocontroller (PI E727) via an STM32 microcontroller.

The system bridges multiple communication layers:
- Ethernet (PC → STM32)
- SPI (STM32 → PCB)
- LVDS (PCB → piezocontroller via DisplayPort)

## System Architecture
PC → Ethernet → STM32 → SPI → LVDS → Piezocontroller (PI E727)

## Repository Structure
- `firmware/` : STM32 firmware (Ethernet, SPI, control logic)
- `pcb/` : Hardware design files (schematics, layout, LVDS drivers)
- `docs/` : System architecture, communication protocols, validation notes

## Current Status
🚧 Hardware bring-up and system validation in progress

## Validation Plan

### 1. LVDS Communication Validation
- Transmit known test patterns (e.g., `0xAAAA`, `0x5555`, walking bits)
- Verify signal integrity using oscilloscope / logic analyzer
- Check LVDS voltage levels and timing alignment

### 2. Communication with PI E727
- Send valid control commands to the piezocontroller
- Verify responses and system behavior
- Confirm correct command interpretation

### 3. STM32 Test Mode (Recommended)
- Implement internal test mode to generate SPI patterns
- Bypass Ethernet to isolate hardware path
- Validate SPI → LVDS pipeline independently

### 4. End-to-End Testing
- Full chain validation:
  PC → Ethernet → STM32 → SPI → LVDS → PI E727
- Confirm system-level functionality and stability

## Next Steps
- [ ] Validate LVDS physical layer
- [ ] Confirm communication with PI E727
- [ ] Implement STM32 test mode for debugging
- [ ] Define and document communication protocols
- [ ] Add error handling and diagnostics

## Development Notes
- Focus on incremental validation (layer by layer)
- Use deterministic test patterns for debugging
- Measure signals rather than relying on assumptions

## License
[Add your license here]
