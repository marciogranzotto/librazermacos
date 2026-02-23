#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "razerinterrupt.h"

#define RAZER_VENDOR_ID 0x1532
#define NAGA_V2_PRO_WIRED  0x00A7
#define NAGA_V2_PRO_WIRELESS 0x00A8

// IOHIDManager input report callback — called when any matching HID device sends an input report.
static void hid_input_report_callback(
    void *context,
    IOReturn result,
    void *sender,
    IOHIDReportType type,
    uint32_t reportID,
    uint8_t *report,
    CFIndex reportLength)
{
    razer_interrupt_listener *listener = (razer_interrupt_listener *)context;

    if (result != kIOReturnSuccess || !listener->running) {
        return;
    }

    // Panel change report format: 05 0E [panel_id] 00 00 ...
    // IOHIDManager includes the report ID in the buffer, so:
    // report[0] = 0x05 (report ID), report[1] = 0x0E, report[2] = panel_id
    if (reportLength >= 3 && report[0] == 0x05 && report[1] == 0x0e) {
        unsigned char panel_id = report[2];

        // Get the product ID from the HID device
        IOHIDDeviceRef device = (IOHIDDeviceRef)sender;
        CFNumberRef pidRef = (CFNumberRef)IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductIDKey));
        int pid = 0;
        if (pidRef) {
            CFNumberGetValue(pidRef, kCFNumberIntType, &pid);
        }

        if (listener->callback) {
            listener->callback((unsigned short)pid, panel_id, listener->callback_context);
        }
    }
}

// Background thread function — runs CFRunLoop for IOHIDManager callbacks.
static void *interrupt_thread_func(void *arg)
{
    razer_interrupt_listener *listener = (razer_interrupt_listener *)arg;
    listener->run_loop = CFRunLoopGetCurrent();

    IOHIDManagerScheduleWithRunLoop(listener->hid_manager, listener->run_loop, kCFRunLoopDefaultMode);

    // Signal that the thread is ready
    pthread_mutex_lock(&listener->ready_mutex);
    listener->thread_ready = 1;
    pthread_cond_signal(&listener->ready_cond);
    pthread_mutex_unlock(&listener->ready_mutex);

    // Run the loop until stopped
    while (listener->running) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
    }

    IOHIDManagerUnscheduleFromRunLoop(listener->hid_manager, listener->run_loop, kCFRunLoopDefaultMode);
    return NULL;
}

razer_interrupt_listener *razer_start_interrupt_listener(
    unsigned short product_id,
    panel_change_callback_t callback,
    void *context)
{
    if (!callback) return NULL;

    // Only start for Naga V2 Pro devices
    if (product_id != NAGA_V2_PRO_WIRED && product_id != NAGA_V2_PRO_WIRELESS) {
        return NULL;
    }

    razer_interrupt_listener *listener = calloc(1, sizeof(razer_interrupt_listener));
    if (!listener) return NULL;

    listener->callback = callback;
    listener->callback_context = context;
    listener->running = 1;
    listener->thread_ready = 0;
    pthread_mutex_init(&listener->ready_mutex, NULL);
    pthread_cond_init(&listener->ready_cond, NULL);

    // Create IOHIDManager
    listener->hid_manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!listener->hid_manager) {
        printf("razer_interrupt: Failed to create IOHIDManager\n");
        pthread_mutex_destroy(&listener->ready_mutex);
        pthread_cond_destroy(&listener->ready_cond);
        free(listener);
        return NULL;
    }

    // Match by vendor ID and product ID only — don't filter by usage page
    // so we can see all HID interfaces from this device
    CFMutableDictionaryRef matchDict = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    int vendorId = RAZER_VENDOR_ID;
    int pid = product_id;

    CFNumberRef vendorRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &vendorId);
    CFNumberRef pidRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &pid);

    CFDictionarySetValue(matchDict, CFSTR(kIOHIDVendorIDKey), vendorRef);
    CFDictionarySetValue(matchDict, CFSTR(kIOHIDProductIDKey), pidRef);

    CFRelease(vendorRef);
    CFRelease(pidRef);

    IOHIDManagerSetDeviceMatching(listener->hid_manager, matchDict);
    CFRelease(matchDict);

    // Open the manager
    IOReturn kr = IOHIDManagerOpen(listener->hid_manager, kIOHIDOptionsTypeNone);
    if (kr != kIOReturnSuccess) {
        printf("razer_interrupt: IOHIDManagerOpen failed: %08x\n", kr);
        CFRelease(listener->hid_manager);
        pthread_mutex_destroy(&listener->ready_mutex);
        pthread_cond_destroy(&listener->ready_cond);
        free(listener);
        return NULL;
    }

    // Register input report callback
    IOHIDManagerRegisterInputReportCallback(
        listener->hid_manager,
        hid_input_report_callback,
        listener);

    // Start background thread
    if (pthread_create(&listener->thread, NULL, interrupt_thread_func, listener) != 0) {
        printf("razer_interrupt: pthread_create failed\n");
        IOHIDManagerClose(listener->hid_manager, kIOHIDOptionsTypeNone);
        CFRelease(listener->hid_manager);
        pthread_mutex_destroy(&listener->ready_mutex);
        pthread_cond_destroy(&listener->ready_cond);
        free(listener);
        return NULL;
    }

    return listener;
}

void razer_stop_interrupt_listener(razer_interrupt_listener *listener)
{
    if (!listener) return;

    listener->running = 0;

    // Wait for the thread to be ready before trying to stop it
    pthread_mutex_lock(&listener->ready_mutex);
    while (!listener->thread_ready) {
        pthread_cond_wait(&listener->ready_cond, &listener->ready_mutex);
    }
    pthread_mutex_unlock(&listener->ready_mutex);

    // Stop the run loop to unblock the thread
    if (listener->run_loop) {
        CFRunLoopStop(listener->run_loop);
    }

    pthread_join(listener->thread, NULL);

    pthread_mutex_destroy(&listener->ready_mutex);
    pthread_cond_destroy(&listener->ready_cond);

    if (listener->hid_manager) {
        IOHIDManagerClose(listener->hid_manager, kIOHIDOptionsTypeNone);
        CFRelease(listener->hid_manager);
    }

    free(listener);
}
