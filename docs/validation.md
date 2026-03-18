# Validation Plan

## Step 1: LVDS Validation
- Send fixed patterns
- Measure signals with oscilloscope
- Verify voltage levels and timing

## Step 2: E727 Communication
- Send valid commands
- Verify responses from controller

## Step 3: STM32 Test Mode
- Generate internal SPI patterns
- Bypass Ethernet communication

## Step 4: End-to-End Test
PC → Ethernet → STM32 → SPI → LVDS → E727
