#pragma once
struct device_z80daisy_interface { int z80daisy_irq_ack() { return 0; } };
struct z80_daisy_chain_interface {
	z80_daisy_chain_interface(const machine_config&, device_t&) {}
	device_z80daisy_interface* daisy_get_irq_device() { return nullptr; }
};
