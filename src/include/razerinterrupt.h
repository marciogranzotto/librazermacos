#ifndef DRIVER_RAZERINTERRUPT_H_
#define DRIVER_RAZERINTERRUPT_H_

#include <IOKit/hid/IOHIDManager.h>
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>

// Callback type for panel change events
// panel_id: 0x00=removed, 0x01=2-btn, 0x03=12-btn, 0x04=6-btn
typedef void (*panel_change_callback_t)(unsigned short product_id, unsigned char panel_id, void *context);

// Opaque handle for an active interrupt listener
typedef struct razer_interrupt_listener {
    IOHIDManagerRef hid_manager;
    CFRunLoopRef run_loop;
    pthread_t thread;
    pthread_mutex_t ready_mutex;
    pthread_cond_t ready_cond;
    volatile int running;
    volatile int thread_ready;
    panel_change_callback_t callback;
    void *callback_context;
} razer_interrupt_listener;

// Start listening for HID input reports from Naga V2 Pro devices.
// Uses IOHIDManager to receive reports without seizing the USB interface.
// Calls callback on a background thread when a panel change report arrives.
// Returns NULL on failure.
razer_interrupt_listener *razer_start_interrupt_listener(
    unsigned short product_id,
    panel_change_callback_t callback,
    void *context);

// Stop and clean up the interrupt listener.
void razer_stop_interrupt_listener(razer_interrupt_listener *listener);

#endif
