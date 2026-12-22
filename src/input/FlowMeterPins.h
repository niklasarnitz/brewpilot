#pragma once

class StateHandler;

// Counts the pulses of every installed flow meter in an interrupt. False when an interrupt cannot be set up.
bool startFlowMeters(StateHandler &machine);
