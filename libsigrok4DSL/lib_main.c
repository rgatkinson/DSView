/*
 * This file is part of the DSView project.
 * DSView is based on PulseView.
 *
 * Copyright (C) 2022 DreamSourceLab <support@dreamsourcelab.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301 USA
 */

#include "libsigrok-internal.h"
#include "log.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define MAX_DEVCIE_LIST_LENGTH  20

// Wait the device reconnect for 500ms.
#define CHECK_DEV_RECONNECT_TIMES 5

// Where the USB devices have to be polled, do it once a second.
#define POLL_USB_DEVICES_TIMES 10

// Windows may still be loading the driver of a new device for this time, in ms.
#define USB_DEVICE_START_TIME 500

#undef LOG_PREFIX
#define LOG_PREFIX "lib_main: "

// Have been encoding.
char DS_RES_PATH[DS_MAX_PATH_SIZE];

char DS_USR_PATH[DS_MAX_PATH_SIZE];

// A USB device came or went.
struct usb_hotplug_event
{
	struct libusb_device *dev; // With a reference, or NULL if the device has to be looked for.
	int event;
};

// A USB device that went, but may be back at once.
struct detached_usb_device
{
	struct libusb_device *dev; // With a reference.
	int wait_times;
};

/**
 * If several mutexes are needed, they are locked in this order: device_mutex, collect_mutex,
 * the one of the session, mutext. The collect thread needs mutext to forward its data, so
 * nobody may wait for the end of that thread while mutext is locked.
 */
struct sr_lib_context
{
	dslib_event_callback_t event_callback;
	struct sr_context *sr_ctx;
	GSList *device_list; // All device instance, sr_dev_inst* type
	pthread_mutex_t mutext;
	int lib_exit_flag;
	GMutex usb_event_mutex; // For usb_events only. Nothing else is done while it is locked.
	GSList *usb_events; // usb_hotplug_event* type, for the hotplug thread
	GSList *detached_usb_devices; // detached_usb_device* type
	struct sr_dev_inst *actived_device_instance;
	GMutex device_mutex; // To open or close a device, and to start a capture.
	GThread *hotplug_thread;
	int is_collecting; // Set while device_mutex is locked, reset while collect_mutex is.
	int collect_thread_count;
	GMutex collect_mutex;
	GCond collect_end_cond; // collect_thread_count is less.
	ds_datafeed_callback_t data_forward_callback;
	int callback_thread_count;
	int is_delay_destory_actived_device;
	int is_stop_by_detached;
	int transaction_id;
	int transaction_command;
	int last_error;
	int is_reloading_list;
	int is_polling_usb_devices;
	GSList *polled_usb_devices; // libusb_device* type, with a reference to each
	int firmware_upload_count;
};

static void hotplug_event_listen_callback(struct libusb_context *ctx, struct libusb_device *dev, int event);
static void add_usb_event(struct libusb_device *dev, int event);
static void free_usb_events();
static void free_detached_usb_devices();
static struct libusb_device* get_usb_device(const struct sr_dev_inst *dev);
static struct sr_dev_inst* find_usb_device_instance(struct libusb_device *usb_dev);
static int stop_collect(int bDetached);
static gpointer usb_hotplug_process_proc(gpointer data);
static void destroy_device_instance(struct sr_dev_inst *dev);
static void close_device_instance(struct sr_dev_inst *dev);
static int open_device_instance(struct sr_dev_inst *dev);
static gpointer collect_run_proc(gpointer data);
static void post_event_async(int event);
static void send_event(int event);
static void make_demo_device_to_list();
static void process_attach_event(int isEvent);
static void process_detach_event(GSList *usb_devs);
static struct libusb_device* get_new_attached_usb_device();
static struct libusb_device* get_new_detached_usb_device();
static void wait_for_missing_usb_devices();
static void get_polled_usb_devices();
static void free_polled_usb_devices();
static void poll_usb_devices();
static void unref_usb_device(gpointer dev);

static struct sr_lib_context lib_ctx = {
	.event_callback = NULL,
	.sr_ctx = NULL,
	.device_list = NULL,
	.hotplug_thread = NULL,
	.lib_exit_flag = 0,
	.usb_events = NULL,
	.detached_usb_devices = NULL,
	.actived_device_instance = NULL,
	.data_forward_callback = NULL,
	.is_collecting = 0,
	.collect_thread_count = 0,
	.callback_thread_count = 0,
	.is_delay_destory_actived_device = 0,
	.is_stop_by_detached = 0,
	.transaction_id = 0,
	.transaction_command = DEV_TRANS_NONE,
	.last_error = SR_OK,
	.is_reloading_list = 0,
	.is_polling_usb_devices = 0,
	.polled_usb_devices = NULL,
	.firmware_upload_count = 0,
};

/**
 * Must call first
 */
SR_API int ds_lib_init()
{
	int ret = 0;
	struct sr_dev_driver **drivers = NULL;
	struct sr_dev_driver **dr = NULL;

	if (lib_ctx.sr_ctx != NULL)
	{
		return SR_ERR_HAVE_DONE;
	}

	sr_log_init(); // try init log

	sr_info("Init %s.", SR_LIB_NAME);

	pthread_mutex_init(&lib_ctx.mutext, NULL); // init locker

	// Init trigger.
	ds_trigger_init();

	ret = sr_init(&lib_ctx.sr_ctx);
	if (ret != SR_OK)
	{
		// Without USB, the demo device and files can still be used.
		make_demo_device_to_list();
		return ret;
	}
	lib_ctx.lib_exit_flag = 0;
	lib_ctx.firmware_upload_count = 0;

	// Initialise all libsigrok drivers
	drivers = sr_driver_list();
	for (dr = drivers; *dr; dr++)
	{
		if (sr_driver_init(lib_ctx.sr_ctx, *dr) != SR_OK)
		{
			sr_err("Failed to initialize driver '%s'", (*dr)->name);
			return SR_ERR;
		}
	}

	make_demo_device_to_list();

	lib_ctx.sr_ctx->hotplug_tv.tv_sec = 0;
	lib_ctx.sr_ctx->hotplug_tv.tv_usec = 0;
	
	/**
	 * User can use custom hotplug function.
	*/
	lib_ctx.sr_ctx->listen_hotplug_ext = NULL;
	lib_ctx.sr_ctx->close_hotplug_ext = NULL;
	lib_ctx.sr_ctx->hotplug_wait_timout_ext = NULL;

#ifdef _WIN32
	#ifdef HAVE_EXTERN_INIT
		lib_extern_init(lib_ctx.sr_ctx);
	#endif
#endif

	// Taken before the scan, so that a device plugged in after it counts as a new one.
	get_polled_usb_devices();

	// Scan the all hardware device.
	sr_info("Scan all connected hardware device.");
	process_attach_event(0);

	if (sr_listen_hotplug(lib_ctx.sr_ctx, hotplug_event_listen_callback) == SR_OK)
	{
		free_polled_usb_devices();
	}
	else
	{
		sr_info("There are no hotplug events, will poll the USB devices.");
		lib_ctx.is_polling_usb_devices = 1;
	}

	/** Start usb hotplug thread */
	lib_ctx.hotplug_thread = g_thread_new("hotplug_proc", usb_hotplug_process_proc, (gpointer)0);

	return SR_OK;
}

#ifndef _WIN32
SR_PRIV int lib_extern_init(struct sr_context *ctx){
	(void)ctx;
	return SR_OK;
}
#endif

/**
 * Free all resource before program exits
 */
SR_API int ds_lib_exit()
{
	GSList *l;

	if (lib_ctx.sr_ctx == NULL)
	{
		return SR_ERR_HAVE_DONE;
	}

	sr_info("Uninit %s.", SR_LIB_NAME);

	ds_release_actived_device();
	sr_close_hotplug(lib_ctx.sr_ctx);

	lib_ctx.lib_exit_flag = 1; // all thread to exit

	if (lib_ctx.hotplug_thread != NULL)
	{
		g_thread_join(lib_ctx.hotplug_thread);
		lib_ctx.hotplug_thread = NULL;
	}

	free_polled_usb_devices();
	lib_ctx.is_polling_usb_devices = 0;
	free_usb_events();
	free_detached_usb_devices();

	// The device is not in list.
	if (lib_ctx.is_delay_destory_actived_device && lib_ctx.actived_device_instance != NULL)
	{
		sr_info("The current device is delayed for destruction, handle:%p", lib_ctx.actived_device_instance->handle);
		destroy_device_instance(lib_ctx.actived_device_instance);
		lib_ctx.actived_device_instance = NULL;
		lib_ctx.is_delay_destory_actived_device = 0;
	}

	// Release all device
	for (l = lib_ctx.device_list; l; l = l->next)
	{
		destroy_device_instance((struct sr_dev_inst *)l->data);
	}
	g_safe_free_list(lib_ctx.device_list);
	lib_ctx.actived_device_instance = NULL;

	pthread_mutex_destroy(&lib_ctx.mutext); // uninit locker

	// Uninit trigger.
	ds_trigger_destroy();

	if (sr_exit(lib_ctx.sr_ctx) != SR_OK)
	{
		sr_err("call sr_exit error");
	}
	lib_ctx.sr_ctx = NULL;

	sr_hw_cleanup_all();

	sr_log_uninit(); // try uninit log

	return SR_OK;
}

static void set_path(char *buf, size_t size, const char *dir)
{
	memset(buf, 0, size);

	if (dir && g_strlcpy(buf, dir, size) >= size){
		// A cut path would be another folder.
		sr_err("The path is too long: \"%s\"", dir);
		buf[0] = '\0';
	}
}

/**
 * Set the firmware binary file directory
 */
SR_API void ds_set_firmware_resource_dir(const char *dir)
{  
	set_path(DS_RES_PATH, sizeof(DS_RES_PATH), dir);
}

/**
 * Set user data directory.
*/
SR_API void ds_set_user_data_dir(const char *dir)
{ 
	set_path(DS_USR_PATH, sizeof(DS_USR_PATH), dir);
}

/**
 * Set event callback, event type see enum libsigrok_event_type
 */
SR_API void ds_set_event_callback(dslib_event_callback_t cb)
{
	lib_ctx.event_callback = cb;
}

/**
 * Set the data receive callback.
 */
SR_API void ds_set_datafeed_callback(ds_datafeed_callback_t cb)
{
	lib_ctx.data_forward_callback = cb;
}

SR_API int ds_get_device_list(struct ds_device_base_info **out_list, int *out_count)
{
	int num;
	struct ds_device_base_info *p = NULL;
	GSList *l;
	struct sr_dev_inst *dev;
	void *buf = NULL;

	if (out_list == NULL)
	{
		return SR_ERR_ARG;
	}
	*out_list = NULL;

	pthread_mutex_lock(&lib_ctx.mutext);

	num = g_slist_length(lib_ctx.device_list);
	if (num == 0)
	{
		pthread_mutex_unlock(&lib_ctx.mutext);
		return SR_OK;
	}

	buf = g_try_malloc0(sizeof(struct ds_device_base_info) * (num + 1));
	if (buf == NULL)
	{	
		sr_err("%s,ERROR:failed to alloc memory.", __func__);
		pthread_mutex_unlock(&lib_ctx.mutext);
		return SR_ERR_MALLOC;
	}

	p = (struct ds_device_base_info*)buf;

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		p->handle = dev->handle;
		strncpy(p->name, (const char*)dev->name, sizeof(p->name) - 1);
		p++;
	}

	p->handle = 0; // is the end
	p->name[0] = '\0';

	if (out_count)
	{
		*out_count = num;
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	*out_list = (struct ds_device_base_info*)buf;
	return SR_OK;
}

/**
 * Active a device.
 */
SR_API int ds_active_device(ds_device_handle handle)
{
	GSList *l;
	struct sr_dev_inst *dev;
	int bFind = 0;
	int ret;
	struct sr_dev_inst *old_dev;

	lib_ctx.last_error = SR_OK;

	if (handle == NULL_HANDLE)
	{
		return SR_ERR_ARG;
	}

	ret = SR_OK;
	old_dev = NULL;

	sr_info("Start activating device.");

	if (ds_is_collecting())
	{
		sr_err("Error!the current device is collecting,can not switch to it.");
		return SR_ERR_CALL_STATUS;
	}

	g_mutex_lock(&lib_ctx.device_mutex);
	pthread_mutex_lock(&lib_ctx.mutext);

	if (lib_ctx.actived_device_instance != NULL)
	{
		if (lib_ctx.is_delay_destory_actived_device)
		{
			sr_info("The current device is delayed for destruction, name:\"%s\", handle:%p",
				lib_ctx.actived_device_instance->name,
				lib_ctx.actived_device_instance->handle);
			destroy_device_instance(lib_ctx.actived_device_instance);
			lib_ctx.actived_device_instance = NULL;
			lib_ctx.is_delay_destory_actived_device = 0;
		}
		else
		{
			sr_info("Close the previous device, name:\"%s\"", 
					lib_ctx.actived_device_instance->name);
			close_device_instance(lib_ctx.actived_device_instance);
			old_dev = lib_ctx.actived_device_instance;
		}
	}

	// To open the new.
	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		if (dev->handle == handle)
		{
			bFind = 1;

			if (dev->dev_type == DEV_TYPE_USB && DS_RES_PATH[0] == '\0'){
				sr_err("Please call ds_set_firmware_resource_dir() to set the firmware resource path.");
			}

			if (dev->dev_type == DEV_TYPE_FILELOG)
				sr_info("Activating virtual device name: \"%s\".", dev->name);
			else
				sr_info("Activating device name: \"%s\".", dev->name);

			ret = open_device_instance(dev);

			if (ret == SR_OK)
			{
				lib_ctx.actived_device_instance = dev;
				dev->actived_times++;
			}
			break;
		}
	}

	if (!bFind)
	{
		sr_err("Active device error, can't find the device.");
		ret = SR_ERR_CALL_STATUS;
		lib_ctx.last_error = ret;
	}

	if (ret != SR_OK)
	{
		// Failed to switch new device.
		if(lib_ctx.device_list != NULL && old_dev == NULL){
			old_dev = lib_ctx.device_list->data;
		}

		if (old_dev != NULL){
			if (old_dev->dev_type == DEV_TYPE_USB){
				sr_err("Open device error! Will switch to \"%s\", handle:%p.",
					old_dev->name,
					old_dev->handle);
			}
			else{
				sr_err("Open device error! Will switch to \"%s\".",
					old_dev->name);
			}
		
			lib_ctx.actived_device_instance = old_dev;
			ret = open_device_instance(old_dev);

			// The previous device can be gone too. The first in the list is the demo device, which
			// can always be opened. If it is the same device that was only closed, as after the
			// computer slept, it stays: the hotplug thread finds out whether it is gone.
			if (ret != SR_OK && old_dev->handle != handle && lib_ctx.device_list != NULL && lib_ctx.device_list->data != old_dev){
				sr_err("Open device error! Will switch to the first one in the list.");
				lib_ctx.actived_device_instance = lib_ctx.device_list->data;
				ret = open_device_instance(lib_ctx.actived_device_instance);
			}
		}
	}

	pthread_mutex_unlock(&lib_ctx.mutext);
	g_mutex_unlock(&lib_ctx.device_mutex);

	sr_info("Activating device end.");

	return ret;
}

/**
 * Active a device
 * if @index is -1, will select the last one.
 */
SR_API int ds_active_device_by_index(int index)
{
	GSList *l;
	struct sr_dev_inst *dev;
	ds_device_handle handle = NULL_HANDLE;
	ds_device_handle lst_handle = NULL_HANDLE;
	int i = 0;

	pthread_mutex_lock(&lib_ctx.mutext);

	// Get index
	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		lst_handle = dev->handle;

		if (index == i)
		{
			handle = dev->handle;
			break;
		}
		++i;
	}
	pthread_mutex_unlock(&lib_ctx.mutext);

	if (index == -1)
	{
		handle = lst_handle; // Get the last one.
	}

	if (handle == NULL_HANDLE)
	{
		sr_err("ds_active_device_by_index(), index is error!");
		return SR_ERR_CALL_STATUS;
	}

	return ds_active_device(handle);
}

/**
 * Get the selected device index.
 */
SR_API int ds_get_actived_device_index()
{
	int dex = -1;
	GSList *l = NULL;
	int i = 0;
	
	(void)l;

	if (lib_ctx.actived_device_instance == NULL)
	{
		return -1;
	}

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		if ((struct sr_dev_inst *)l->data == lib_ctx.actived_device_instance)
		{
			dex = i;
			break;
		}
		i++;
	}
	pthread_mutex_unlock(&lib_ctx.mutext);

	return dex;
}

/**
 * Detect whether the active device exists
 */
SR_API int ds_have_actived_device()
{
	if (lib_ctx.actived_device_instance != NULL)
	{
		return 1;
	}
	return 0;
}

/**
 * Create a device from session file, and append to the list.
 */
SR_API int ds_device_from_file(const char *file_path)
{ 	
	struct sr_dev_inst *dev;
	int ret;

	if (file_path == NULL || *file_path == '\0'){
		sr_err("Error!File name is empty.");
		return SR_ERR_ARG;
	}

	dev = NULL;
	ret = sr_new_virtual_device(file_path, &dev);

	if (ret != SR_OK){
		lib_ctx.last_error = ret;
		return ret;
	}

	pthread_mutex_lock(&lib_ctx.mutext);
	lib_ctx.device_list = g_slist_append(lib_ctx.device_list, dev);
	pthread_mutex_unlock(&lib_ctx.mutext);

	return SR_OK;
}

/**
 * Get the decive supports work mode, mode list: LOGIC、ANALOG、DSO
 * return type see struct sr_dev_mode.
 */
SR_API const GSList *ds_get_actived_device_mode_list()
{
	struct sr_dev_inst *dev;

	dev = lib_ctx.actived_device_instance;

	if (dev == NULL)
	{
		sr_err("Have no actived device.");
		return NULL;
	}
	if (dev->driver == NULL || dev->driver->dev_mode_list == NULL)
	{
		sr_err("Module not implemented.");
		return NULL;
	}

	return dev->driver->dev_mode_list(dev);
}

/**
 * Remove one device from the list, and destory it.
 * User need to call ds_get_device_list() to get the new list.
 */
SR_API int ds_remove_device(ds_device_handle handle)
{
	GSList *l;
	struct sr_dev_inst *dev;
	int bFind = 0;

	if (handle == NULL_HANDLE)
		return SR_ERR_ARG;

	if (lib_ctx.actived_device_instance != NULL 
		&& lib_ctx.actived_device_instance->handle == handle 
			&& ds_is_collecting())
	{
		sr_err("Device is collecting, can't remove it.");
		return SR_ERR_CALL_STATUS;
	}

	g_mutex_lock(&lib_ctx.device_mutex);

	if (lib_ctx.actived_device_instance != NULL 
		&& lib_ctx.is_delay_destory_actived_device 
			&& lib_ctx.actived_device_instance->handle == handle)
	{
		sr_info("The current device is delayed for destruction, handle:%p", lib_ctx.actived_device_instance->handle);
		destroy_device_instance(lib_ctx.actived_device_instance);
		lib_ctx.actived_device_instance = NULL;
		lib_ctx.is_delay_destory_actived_device = 0;
	}

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		if (dev->handle == handle)
		{
			lib_ctx.device_list = g_slist_remove(lib_ctx.device_list, l->data);

			if (dev == lib_ctx.actived_device_instance)
			{
				lib_ctx.actived_device_instance = NULL;
			}

			destroy_device_instance(dev);
			bFind = 1;
			break;
		}
	}
	pthread_mutex_unlock(&lib_ctx.mutext);
	g_mutex_unlock(&lib_ctx.device_mutex);

	if (bFind == 0)
		return SR_ERR_CALL_STATUS;

	return SR_OK;
}

/**
 * Get the actived device info.
 * If the actived device is not exists, the handle filed will be set null.
 */
SR_API int ds_get_actived_device_info(struct ds_device_full_info *fill_info)
{
	struct sr_dev_inst *dev;
	struct ds_device_full_info *p;
	int ret; 
 

	if (fill_info == NULL)
		return SR_ERR_ARG;

	ret = SR_ERR_CALL_STATUS;

	p = fill_info;

	// The strings that are cut below need their end.
	memset(p, 0, sizeof(*p));

	p->handle = NULL_HANDLE;
	p->name[0] = '\0';
	p->path[0] = '\0';
	p->driver_name[0] = '\0';
	p->dev_type = DEV_TYPE_UNKOWN;
	p->di = NULL;
	p->actived_times = 0;

	pthread_mutex_lock(&lib_ctx.mutext);

	dev = lib_ctx.actived_device_instance;
	if (dev != NULL)
	{
		p->handle = dev->handle;
		p->dev_type = dev->dev_type;
		p->di = dev;
		p->actived_times = dev->actived_times;
		strncpy(p->name, (const char*)dev->name, sizeof(p->name) - 1);

		if (dev->driver && dev->driver->name)
		{
			strncpy(p->driver_name, dev->driver->name, sizeof(p->driver_name) - 1);
		}

		if ((dev->dev_type == DEV_TYPE_FILELOG || dev->dev_type == DEV_TYPE_DEMO) && dev->path != NULL){
			strncpy(p->path, dev->path, sizeof(p->path) - 1);
		}
		ret = SR_OK;
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	return ret;
}

/**
 * Get actived device work model. mode list:LOGIC、ANALOG、DSO
 */
SR_API int ds_get_actived_device_mode()
{
	int mode = UNKNOWN_DSL_MODE;
	pthread_mutex_lock(&lib_ctx.mutext);

	if (lib_ctx.actived_device_instance != NULL)
	{
		mode = lib_ctx.actived_device_instance->mode;
	}
	pthread_mutex_unlock(&lib_ctx.mutext);

	return mode;
}

/**
 * Start collect data
 */
SR_API int ds_start_collect()
{
	int ret;
	struct sr_dev_inst *di;
	di = lib_ctx.actived_device_instance;

	lib_ctx.last_error = SR_OK;

	sr_info("Start collect.");

	if (ds_is_collecting())
	{
		sr_err("Error,it's collecting!");
		return SR_ERR_CALL_STATUS;
	}
	if (di == NULL)
	{
		sr_err("Please set a current device first.");
		return SR_ERR_CALL_STATUS;
	}
	if (di->status == SR_ST_INITIALIZING)
	{
		sr_err("Error!The device is initializing.");
		return SR_ERR_CALL_STATUS;
	}
	if (ds_channel_is_enabled() == 0)
	{
		sr_err("There have no useable channel, unable to collect.");
		return SR_ERR_CALL_STATUS;
	}
	if (lib_ctx.data_forward_callback == NULL)
	{
		sr_err("Error! Data forwarding callback is not set, see \"ds_set_datafeed_callback()\".");
		return SR_ERR_CALL_STATUS;
	}

	// Create new session.
	sr_session_new();

	// The hotplug thread may be just closing or opening it.
	g_mutex_lock(&lib_ctx.device_mutex);

	if (di->status != SR_ST_ACTIVE)
	{
		ret = open_device_instance(di); // open device
		if (ret != SR_OK)
		{
			g_mutex_unlock(&lib_ctx.device_mutex);
			sr_err("Open device error!");
			return ret;
		}
	}

	lib_ctx.is_stop_by_detached = 0;
	g_atomic_int_inc(&lib_ctx.collect_thread_count);
	g_atomic_int_set(&lib_ctx.is_collecting, 1);

	g_mutex_unlock(&lib_ctx.device_mutex);

	// Nobody joins the thread, stop_collect() waits for its end.
	g_thread_unref(g_thread_new("collect_proc", collect_run_proc, (gpointer)0));

	return SR_OK;
}

static gpointer collect_run_proc(gpointer data)
{
	(void)data;

	int ret;
	struct sr_dev_inst *di;
	int bError;
	int bDetached;
	
	bError = 0;
	di = lib_ctx.actived_device_instance;

	send_event(DS_EV_COLLECT_TASK_START);

	sr_info("Collect thread start.");

	if (di == NULL || di->driver == NULL || di->driver->dev_acquisition_start == NULL)
	{
		sr_err("The device cannot be used.");
		bError = 1;
		goto END;
	}

	ret = di->driver->dev_acquisition_start(di, (void *)di);
	if (ret != SR_OK)
	{
		sr_err("Failed to start acquisition of device in "
			   "running session: %d",
			   ret);
		bError = 1;
		goto END;
	}

	send_event(DS_EV_DEVICE_RUNNING);

	ret = sr_session_run();

	send_event(DS_EV_DEVICE_STOPPED);

	if (ret != SR_OK)
	{
		sr_err("Run session error!");
		bError = 1;
		goto END;
	}

END:
	sr_info("Collect thread end.");

	// Before the event: whoever gets that may start the next task at once.
	g_mutex_lock(&lib_ctx.collect_mutex);
	bDetached = lib_ctx.is_stop_by_detached;
	g_atomic_int_set(&lib_ctx.is_collecting, 0);
	g_mutex_unlock(&lib_ctx.collect_mutex);

	if (bError)
		send_event(DS_EV_COLLECT_TASK_END_BY_ERROR);
	else if (bDetached)
        post_event_async(DS_EV_COLLECT_TASK_END_BY_DETACHED);
	else
		send_event(DS_EV_COLLECT_TASK_END); // Normal end.

	g_mutex_lock(&lib_ctx.collect_mutex);
	g_atomic_int_add(&lib_ctx.collect_thread_count, -1);
	g_cond_broadcast(&lib_ctx.collect_end_cond);
	g_mutex_unlock(&lib_ctx.collect_mutex);

	return NULL;
}

/**
 * Stop collect data, but not close the device.
 */
SR_API int ds_stop_collect()
{ 
	return stop_collect(0);
}

/**
 * Stop collect data, and wait for the end of the collect thread. The user's thread and the
 * hotplug thread may do that at the same time.
 */
static int stop_collect(int bDetached)
{
	int bCollecting;

	sr_info("Stop collect.");

	g_mutex_lock(&lib_ctx.collect_mutex);

	bCollecting = ds_is_collecting();

	if (bCollecting)
	{
		if (bDetached)
			lib_ctx.is_stop_by_detached = 1;

		// Stop current session.
		sr_session_stop();

		// Wait the collect thread ends.
		while (g_atomic_int_get(&lib_ctx.collect_thread_count) > 0)
			g_cond_wait(&lib_ctx.collect_end_cond, &lib_ctx.collect_mutex);
	}

	g_mutex_unlock(&lib_ctx.collect_mutex);

	if (!bCollecting)
	{
		sr_err("It's not collecting now.");
		return SR_ERR_CALL_STATUS;
	}

	return SR_OK;
}

/**
 * Check if the device is collecting.
 */
SR_API int ds_is_collecting()
{
	return g_atomic_int_get(&lib_ctx.is_collecting);
}

SR_API int ds_release_actived_device()
{
	if (lib_ctx.actived_device_instance == NULL){
		return SR_ERR_CALL_STATUS;
	}

	if (ds_is_collecting()){
		ds_stop_collect();
	}

	if (lib_ctx.actived_device_instance->dev_type == DEV_TYPE_USB)
	{
		sr_info("Release current actived device. name:\"%s\", handle:%p", 
			lib_ctx.actived_device_instance->name,
			lib_ctx.actived_device_instance->handle);
	}
	else
	{
		sr_info("Release current actived device. name:\"%s\"", 
			lib_ctx.actived_device_instance->name);
	}	

	g_mutex_lock(&lib_ctx.device_mutex);
	close_device_instance(lib_ctx.actived_device_instance);
	g_mutex_unlock(&lib_ctx.device_mutex);

	// Destroy current session.
	sr_session_destroy();

	return SR_OK;
}

int ds_trigger_is_enabled()
{
	GSList *l;
	struct sr_channel *p;
	int ret;

	ret = 0;
	pthread_mutex_lock(&lib_ctx.mutext);

	if (lib_ctx.actived_device_instance != NULL)
	{
		for (l = lib_ctx.actived_device_instance->channels; l; l = l->next)
		{
			p = (struct sr_channel *)l->data;
			if (p->trigger && p->trigger[0] != '\0')
			{
				ret = 1;
				break;
			}
		}
	}
	pthread_mutex_unlock(&lib_ctx.mutext);

	return ret;
}

SR_API int ds_trigger_reset()
{
	return ds_trigger_init();
}

/**-------------------public end ---------------*/

/**-------------------config -------------------*/
SR_API int ds_get_actived_device_config(const struct sr_channel *ch,
										const struct sr_channel_group *cg,
										int key, GVariant **data)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		sr_err("Have no actived device.");
		return SR_ERR_CALL_STATUS;
	}

	return sr_config_get(lib_ctx.actived_device_instance->driver,
						 lib_ctx.actived_device_instance,
						 ch,
						 cg,
						 key,
						 data);
}

SR_API int ds_set_actived_device_config(const struct sr_channel *ch,
										const struct sr_channel_group *cg,
										int key, GVariant *data)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		sr_err("Have no actived device.");
		return SR_ERR_CALL_STATUS;
	}

	return sr_config_set(
		lib_ctx.actived_device_instance,
		(struct sr_channel*)ch,
		(struct sr_channel_group*)cg,
		key,
		data);
}

SR_API int ds_get_actived_device_config_list(const struct sr_channel_group *cg,
											 int key, GVariant **data)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		sr_err("Have no actived device.");
		return SR_ERR_CALL_STATUS;
	}

	return sr_config_list(lib_ctx.actived_device_instance->driver,
						  lib_ctx.actived_device_instance,
						  cg,
						  key,
						  data);
}

SR_API const struct sr_config_info *ds_get_actived_device_config_info(int key)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		sr_err("Have no actived device.");
		return NULL;
	}

	return sr_config_info_get(key);
}

SR_API int ds_get_actived_device_status(struct sr_status *status, gboolean prg)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		sr_err("Have no actived device.");
		return SR_ERR_CALL_STATUS;
	}

	return sr_status_get(lib_ctx.actived_device_instance, status, prg);
}

SR_API struct sr_config *ds_new_config(int key, GVariant *data)
{
	return sr_config_new(key, data);
}

SR_API void ds_free_config(struct sr_config *src)
{
	sr_config_free(src);
}

SR_API int ds_dsl_option_value_to_code(int work_mode, int config_id, const char *value)
{ 
	if (work_mode == LOGIC)
		return sr_dslogic_option_value_to_code(lib_ctx.actived_device_instance, config_id, value);
	else
		return sr_dscope_option_value_to_code(lib_ctx.actived_device_instance, config_id, value);
}

SR_API int ds_get_actived_device_init_status(int *status)
{
	if (lib_ctx.actived_device_instance != NULL && status != NULL)
	{
		*status = lib_ctx.actived_device_instance->status;
		return SR_OK;
	}

	return SR_ERR;
}

/**
 * Get where a device is plugged in, such as "1-4.2".
 */
SR_API int ds_get_device_usb_port(ds_device_handle handle, char *buf, int size)
{
	GSList *l;
	struct sr_dev_inst *dev;
	struct libusb_device *usb_dev;
	uint8_t ports[8];
	int num;
	int i;
	int len;
	int ret = SR_ERR_ARG;

	if (buf == NULL || size <= 0)
		return SR_ERR_ARG;

	buf[0] = '\0';

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		usb_dev = get_usb_device(dev);
		if (dev->handle != handle || usb_dev == NULL)
			continue;

		len = g_snprintf(buf, size, "%d", libusb_get_bus_number(usb_dev));
		num = libusb_get_port_numbers(usb_dev, ports, sizeof(ports));

		for (i = 0; i < num && len < size; i++)
			len += g_snprintf(buf + len, size - len, "%c%d", i == 0 ? '-' : '.', ports[i]);

		ret = (num > 0 && len < size) ? SR_OK : SR_ERR;
		break;
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	return ret;
}

/**
 * Get how many devices were given their firmware since ds_lib_init().
 */
SR_API int ds_get_firmware_upload_count()
{
	int count;

	pthread_mutex_lock(&lib_ctx.mutext);
	count = lib_ctx.firmware_upload_count;
	pthread_mutex_unlock(&lib_ctx.mutext);

	return count;
}

/**
 * Get the channel modes of the current device.
 */
SR_API int ds_get_actived_device_channel_modes(struct ds_channel_mode_info *modes, int max_count)
{
	return sr_dslogic_channel_modes(lib_ctx.actived_device_instance, modes, max_count);
}

/**-----------channel -------------*/
SR_API int ds_enable_device_channel(const struct sr_channel *ch, gboolean enable)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		return SR_ERR_CALL_STATUS;
	}
	return sr_enable_device_channel(lib_ctx.actived_device_instance, ch, enable);
}

SR_API int ds_enable_device_channel_index(int ch_index, gboolean enable)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		return SR_ERR_CALL_STATUS;
	}
	return sr_dev_probe_enable(lib_ctx.actived_device_instance, ch_index, enable);
}

SR_API int ds_set_device_channel_name(int ch_index, const char *name)
{
	if (lib_ctx.actived_device_instance == NULL)
	{
		return SR_ERR_CALL_STATUS;
	}
	return sr_dev_probe_name_set(lib_ctx.actived_device_instance, ch_index, name);
}

/**
 *  check that at least one probe is enabled
 */
int ds_channel_is_enabled()
{
	GSList *l;
	struct sr_channel *p;
	int ret;

	ret = 0;
	pthread_mutex_lock(&lib_ctx.mutext);

	if (lib_ctx.actived_device_instance != NULL)
	{
		for (l = lib_ctx.actived_device_instance->channels; l; l = l->next)
		{
			p = (struct sr_channel *)l->data;
			if (p->enabled)
			{
				ret = 1;
				break;
			}
		}
	}
	pthread_mutex_unlock(&lib_ctx.mutext);
	return ret;
}

GSList *ds_get_actived_device_channels()
{
	if (lib_ctx.actived_device_instance != NULL)
	{
		return lib_ctx.actived_device_instance->channels;
	}
	return NULL;
}

/**-------------------config end-------------------*/

/**-------------------internal function ---------------*/
/**
 * Check whether the USB device is in the device list.
 */
SR_PRIV int sr_usb_device_is_exists(libusb_device *usb_dev)
{
	int bFind;

	if (lib_ctx.is_reloading_list){
		return 0;
	}

	if (usb_dev == NULL)
	{
		sr_err("sr_usb_device_is_exists(), @usb_dev is null.");
		return 0;
	}

	pthread_mutex_lock(&lib_ctx.mutext);
	bFind = find_usb_device_instance(usb_dev) != NULL;
	pthread_mutex_unlock(&lib_ctx.mutext);

	return bFind;
}

/**
 * A device is about to leave the USB bus and come back, because it got its firmware.
 */
SR_PRIV void sr_usb_device_renumerates(libusb_device *usb_dev)
{
	GSList *l;

	/*
	 * On Windows libusb takes a device that comes back for the one it knows, with the
	 * descriptors from before, for as long as somebody has a reference to that.
	 */
	pthread_mutex_lock(&lib_ctx.mutext);
	lib_ctx.firmware_upload_count++;
	l = g_slist_find(lib_ctx.polled_usb_devices, usb_dev);
	if (l != NULL)
	{
		lib_ctx.polled_usb_devices = g_slist_delete_link(lib_ctx.polled_usb_devices, l);
		libusb_unref_device(usb_dev);
	}
	pthread_mutex_unlock(&lib_ctx.mutext);
}

/**
 * Forward the data.
 */
SR_PRIV int ds_data_forward(const struct sr_dev_inst *sdi,
							const struct sr_datafeed_packet *packet)
{
	if (!sdi)
	{
		sr_err("%s: sdi was NULL", __func__);
		return SR_ERR_ARG;
	}

	if (!packet)
	{
		sr_err("%s: packet was NULL", __func__);
		return SR_ERR_ARG;
	}

	if (lib_ctx.data_forward_callback != NULL){
		lib_ctx.data_forward_callback(sdi, packet);
		return SR_OK;
	}
	return SR_ERR;
}

SR_PRIV int current_device_acquisition_stop()
{
	struct sr_dev_inst *di;
	di = lib_ctx.actived_device_instance;
	if (di != NULL && di->driver && di->driver->dev_acquisition_stop)
	{
		return di->driver->dev_acquisition_stop(di, (void *)di);
	}
	return SR_ERR;
}

/**--------------------internal function end-----------*/

/**-------------------private function ---------------*/

static struct libusb_device* get_usb_device(const struct sr_dev_inst *dev)
{
	const struct sr_usb_dev_inst *usb_dev_info = dev->conn;

	if (dev->dev_type != DEV_TYPE_USB || usb_dev_info == NULL){
		return NULL;
	}
	return usb_dev_info->usb_dev;
}

/**
 * Find a USB device in the list. The caller has locked lib_ctx.mutext.
 */
static struct sr_dev_inst* find_usb_device_instance(struct libusb_device *usb_dev)
{
	GSList *l;

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		if (get_usb_device(l->data) == usb_dev){
			return l->data;
		}
	}
	return NULL;
}

/**
 * A device in the list came back as another USB device. Its handle, which the user has, stays.
 */
static int update_device_handle(struct libusb_device *old_dev, struct libusb_device *new_dev)
{
	struct sr_dev_inst *dev;
	struct sr_usb_dev_inst *usb_dev_info;

	g_mutex_lock(&lib_ctx.device_mutex);

	pthread_mutex_lock(&lib_ctx.mutext);
	dev = find_usb_device_instance(old_dev);
	pthread_mutex_unlock(&lib_ctx.mutext);

	// Release the old device and the resource.
	if (dev != NULL && dev == lib_ctx.actived_device_instance)
	{
		// Started after the device had gone, so it can't get any data.
		if (ds_is_collecting())
			stop_collect(1);

		sr_info("To release the old device's resource.");
		close_device_instance(dev);
	}

	if (dev != NULL)
	{
		pthread_mutex_lock(&lib_ctx.mutext);

		usb_dev_info = dev->conn;
		libusb_ref_device(new_dev);
		libusb_unref_device(usb_dev_info->usb_dev);
		usb_dev_info->usb_dev = new_dev;
		usb_dev_info->bus = libusb_get_bus_number(new_dev);
		usb_dev_info->address = libusb_get_device_address(new_dev);

		// Reopen the device by transaction.
		if (dev == lib_ctx.actived_device_instance){
			lib_ctx.transaction_id++;
			lib_ctx.transaction_command = DEV_TRANS_OPEN;
		}

		pthread_mutex_unlock(&lib_ctx.mutext);
	}

	g_mutex_unlock(&lib_ctx.device_mutex);

	return dev != NULL ? SR_OK : SR_ERR;
}

/**
 * hotplug event
 * libusb calls this on any thread that handles its events: also on the collect thread, and on
 * one that waits for a USB transfer with the mutexes locked. So this only takes a note, and
 * the hotplug thread does the work.
 */
static void hotplug_event_listen_callback(struct libusb_context *ctx, struct libusb_device *dev, int event)
{
	(void)ctx;

	add_usb_event(dev, event);
}

static void add_usb_event(struct libusb_device *dev, int event)
{
	struct usb_hotplug_event *usb_event;

	usb_event = g_try_malloc0(sizeof(struct usb_hotplug_event));
	if (usb_event == NULL)
	{
		sr_err("%s,ERROR:failed to alloc memory.", __func__);
		return;
	}

	usb_event->dev = dev != NULL ? libusb_ref_device(dev) : NULL;
	usb_event->event = event;

	g_mutex_lock(&lib_ctx.usb_event_mutex);
	lib_ctx.usb_events = g_slist_append(lib_ctx.usb_events, usb_event);
	g_mutex_unlock(&lib_ctx.usb_event_mutex);
}

static GSList* take_usb_events()
{
	GSList *events;

	g_mutex_lock(&lib_ctx.usb_event_mutex);
	events = lib_ctx.usb_events;
	lib_ctx.usb_events = NULL;
	g_mutex_unlock(&lib_ctx.usb_event_mutex);

	return events;
}

static void free_usb_event(gpointer data)
{
	struct usb_hotplug_event *usb_event = data;

	if (usb_event->dev != NULL)
		libusb_unref_device(usb_event->dev);
	g_free(usb_event);
}

static void free_usb_events()
{
	g_slist_free_full(take_usb_events(), free_usb_event);
}

static void free_detached_usb_device(gpointer data)
{
	struct detached_usb_device *detached = data;

	libusb_unref_device(detached->dev);
	g_free(detached);
}

static void free_detached_usb_devices()
{
	pthread_mutex_lock(&lib_ctx.mutext);
	g_slist_free_full(lib_ctx.detached_usb_devices, free_detached_usb_device);
	lib_ctx.detached_usb_devices = NULL;
	pthread_mutex_unlock(&lib_ctx.mutext);
}

/**
 * Whether two USB devices can be the same one, before and after it lost contact: the same
 * product, at the same speed, on the same port. The profile of a device depends on product and
 * speed.
 */
static int is_same_usb_device(struct libusb_device *dev1, struct libusb_device *dev2)
{
	struct libusb_device_descriptor des1;
	struct libusb_device_descriptor des2;
	uint8_t ports1[8];
	uint8_t ports2[8];
	int num1;
	int num2;

	if (dev1 == dev2){
		return 1;
	}

	if (libusb_get_device_descriptor(dev1, &des1) != 0
		|| libusb_get_device_descriptor(dev2, &des2) != 0
		|| des1.idProduct != des2.idProduct
		|| libusb_get_device_speed(dev1) != libusb_get_device_speed(dev2)
		|| libusb_get_bus_number(dev1) != libusb_get_bus_number(dev2)){
		return 0;
	}

	num1 = libusb_get_port_numbers(dev1, ports1, sizeof(ports1));
	num2 = libusb_get_port_numbers(dev2, ports2, sizeof(ports2));

	return num1 == num2 && (num1 <= 0 || memcmp(ports1, ports2, num1) == 0);
}

/**
 * If the new device is one that has just gone, go on with that, and return 1.
 */
static int process_usb_reconnect(struct libusb_device *usb_dev)
{
	GSList *l;
	struct detached_usb_device *detached = NULL;
	int bListed;
	int bDone = 0;

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.detached_usb_devices; l; l = l->next)
	{
		detached = l->data;
		if (is_same_usb_device(detached->dev, usb_dev))
		{
			lib_ctx.detached_usb_devices = g_slist_delete_link(lib_ctx.detached_usb_devices, l);
			break;
		}
		detached = NULL;
	}

	// The scan for another device may have found this one before its event was processed.
	bListed = detached != NULL && detached->dev != usb_dev && find_usb_device_instance(usb_dev) != NULL;

	pthread_mutex_unlock(&lib_ctx.mutext);

	if (detached == NULL){
		return 0;
	}

	if (!bListed && dsl_check_conf_profile(usb_dev))
	{
		if (update_device_handle(detached->dev, usb_dev) == SR_OK)
		{
			bDone = 1;
			sr_info("----------One device loose contact, but it reconnect success.");
		}
		else
		{
			sr_err("Update reconnected device handle error! can't find the old.");
		}
	}
	else
	{
		// It is a new device. If it lost its power, and with that its firmware, only the scan
		// for new devices uploads that, and the scan skips a device that is in the list.
		GSList usb_devs = {detached->dev, NULL};
		sr_info("----------One device reconnect as a new one.");
		process_detach_event(&usb_devs);
	}

	free_detached_usb_device(detached);

	return bDone;
}

static void process_usb_detached(struct libusb_device *usb_dev)
{
	struct sr_dev_inst *dev;
	struct detached_usb_device *detached;

	g_mutex_lock(&lib_ctx.device_mutex);

	pthread_mutex_lock(&lib_ctx.mutext);
	dev = find_usb_device_instance(usb_dev);
	pthread_mutex_unlock(&lib_ctx.mutext);

	if (dev != NULL && dev == lib_ctx.actived_device_instance && ds_is_collecting())
	{
		sr_info("The collecting device is detached, will stop the collect thread.");
		stop_collect(1);
		close_device_instance(dev);
	}

	g_mutex_unlock(&lib_ctx.device_mutex);

	// It may have left to start its firmware.
	if (dev == NULL){
		return;
	}

	/**
	 * Begin to wait the device reconnect, if timeout, will process the detach event.
	 */
	detached = g_try_malloc0(sizeof(struct detached_usb_device));
	if (detached == NULL)
	{
		sr_err("%s,ERROR:failed to alloc memory.", __func__);
		return;
	}
	detached->dev = libusb_ref_device(usb_dev);

	pthread_mutex_lock(&lib_ctx.mutext);
	lib_ctx.detached_usb_devices = g_slist_append(lib_ctx.detached_usb_devices, detached);
	pthread_mutex_unlock(&lib_ctx.mutext);
}

/**
 * Do what the hotplug events ask for. Returns 1 if there was a scan for new devices.
 */
static int process_usb_events()
{
	GSList *events;
	GSList *l;
	struct usb_hotplug_event *usb_event;
	int bScan = 0;

	events = take_usb_events();

	for (l = events; l; l = l->next)
	{
		usb_event = l->data;

		if (usb_event->dev == NULL){
			if (usb_event->event == USB_EV_HOTPLUG_ATTACH)
				usb_event->dev = get_new_attached_usb_device();
			else
				usb_event->dev = get_new_detached_usb_device();
		}

		if (usb_event->dev == NULL)
		{
			sr_err("process_usb_events(), the device handle is null.");
		}
		else if (usb_event->event == USB_EV_HOTPLUG_ATTACH)
		{
			sr_info("----------One device attached,handle:%p", usb_event->dev);

			if (!process_usb_reconnect(usb_event->dev))
				bScan = 1; // Is a new device attched.
		}
		else if (usb_event->event == USB_EV_HOTPLUG_DETTACH)
		{
			sr_info("----------One device detached,handle:%p", usb_event->dev);

			process_usb_detached(usb_event->dev);
		}
		else
		{
			sr_err("Unknown usb device event");
		}
	}

	g_slist_free_full(events, free_usb_event);

	// A device that comes during the scan has its event in the queue, for the next time.
	if (bScan)
		process_attach_event(1);

	return bScan;
}

/**
 * The devices that did not come back in time are gone.
 */
static void check_detached_usb_devices()
{
	GSList *l;
	GSList *next;
	GSList *usb_devs = NULL;
	struct detached_usb_device *detached;

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.detached_usb_devices; l; l = next)
	{
		next = l->next;
		detached = l->data;

		if (detached->wait_times++ >= CHECK_DEV_RECONNECT_TIMES)
		{
			lib_ctx.detached_usb_devices = g_slist_delete_link(lib_ctx.detached_usb_devices, l);
			usb_devs = g_slist_append(usb_devs, detached->dev); // With its reference.
			g_free(detached);
		}
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	if (usb_devs != NULL)
	{
		process_detach_event(usb_devs);
		g_slist_free_full(usb_devs, unref_usb_device);
	}
}

static void process_attach_event(int isEvent)
{
	struct sr_dev_driver **drivers;
	GSList *dev_list;
	GSList *l;
	struct sr_dev_driver *dr;
	struct sr_dev_inst *new_sdi;
	int num = 0;

	if (isEvent){
		sr_info("Process device attach event.");
	}

	drivers = sr_driver_list();

	while (*drivers)
	{
		dr = *drivers;

		if (dr->driver_type == DRIVER_TYPE_HARDWARE)
		{
			dev_list = dr->scan(NULL);

			if (dev_list != NULL){
				pthread_mutex_lock(&lib_ctx.mutext);
				  
				for (l = dev_list; l; l = l->next)
				{
					new_sdi = l->data;

					if (find_usb_device_instance(get_usb_device(new_sdi)) == NULL){
						lib_ctx.device_list = g_slist_append(lib_ctx.device_list, l->data);
						num++;
					}
					else{
						destroy_device_instance(new_sdi); //Not append to list, so free it.
					}					
				}
				pthread_mutex_unlock(&lib_ctx.mutext);
				g_slist_free(dev_list);
			}
		}

		drivers++;
	}

	// Tell user one new device attched, and the list is updated.
	if (num > 0 && isEvent){
		post_event_async(DS_EV_NEW_DEVICE_ATTACH);
	}
}

/**
 * Remove devices that are gone from the list.
 *
 * @param usb_devs Their libusb_device* pointers.
 */
static void process_detach_event(GSList *usb_devs)
{
	GSList *l;
	struct sr_dev_inst *dev;
	int bCurrent;
	int num;

	sr_info("Process device detach event.");

	bCurrent = 0;
	num = 0;
	pthread_mutex_lock(&lib_ctx.mutext);

	// All of them are removed first: after the event for the current device, the user may
	// switch to the last one in the list at once.
	for (l = usb_devs; l; l = l->next)
	{
		dev = find_usb_device_instance(l->data);

		if (dev != NULL)
		{
			// Found the device, and remove it from list.
			lib_ctx.device_list = g_slist_remove(lib_ctx.device_list, dev);

			if (dev == lib_ctx.actived_device_instance)
			{
				sr_info("The current device will be delayed for destruction, handle:%p", dev->handle);
				lib_ctx.is_delay_destory_actived_device = 1;
				bCurrent = 1;
			}
			else
			{
				destroy_device_instance(dev);
				num++;
			}
		}
	}
	pthread_mutex_unlock(&lib_ctx.mutext);

	// Tell user a new device detached, and the list is updated.
	for (; num > 0; num--){
		post_event_async(DS_EV_INACTIVE_DEVICE_DETACH);
	}
	if (bCurrent){
		post_event_async(DS_EV_CURRENT_DEVICE_DETACH);
	}
}

static gpointer usb_hotplug_process_proc(gpointer data)
{
	(void)data;
	
	sr_info("Hotplug thread start!");

	int cur_trans_id = 0;
	int poll_times = 0;

	while (!lib_ctx.lib_exit_flag)
	{
		xsleep(100);

		sr_hotplug_wait_timout(lib_ctx.sr_ctx);

		if (lib_ctx.is_polling_usb_devices
			&& (++poll_times >= POLL_USB_DEVICES_TIMES || lib_ctx.detached_usb_devices != NULL))
		{
			poll_times = 0;
			poll_usb_devices();
		}

		if (process_usb_events()){
			// A device that got its firmware needs some time to leave.
			poll_times = 0;
		}

		// After the events, for a device that is back already.
		check_detached_usb_devices();
		
		// The event command is changed.
		if (lib_ctx.transaction_id != cur_trans_id)
		{
			cur_trans_id = lib_ctx.transaction_id;

			if (lib_ctx.transaction_command == DEV_TRANS_OPEN){
				g_mutex_lock(&lib_ctx.device_mutex);
				// The user may have opened it by starting a capture.
				if (lib_ctx.actived_device_instance != NULL
					&& lib_ctx.actived_device_instance->status != SR_ST_ACTIVE){
					sr_info("To reopen the current device.");
					open_device_instance(lib_ctx.actived_device_instance);
				}
				g_mutex_unlock(&lib_ctx.device_mutex);
			}
		}
	}

	if (lib_ctx.callback_thread_count > 0)
	{
		sr_info("%d callback thread is actived, waiting all ends...", lib_ctx.callback_thread_count);
	}

	// Wait all callback thread end.
	while (lib_ctx.callback_thread_count > 0)
	{
		xsleep(100);
	}

	sr_info("Hotplug thread end!");

	return NULL;
}

static void make_demo_device_to_list()
{
	struct sr_dev_driver **drivers;
	struct sr_dev_driver *dr;
	GSList *dev_list;
	GSList *l;

	drivers = sr_driver_list();

	while (*drivers)
	{
		dr = *drivers;

		if (dr->driver_type == DRIVER_TYPE_DEMO)
		{
			dev_list = dr->scan(NULL);

			if (dev_list != NULL)
			{

				for (l = dev_list; l; l = l->next)
				{
					lib_ctx.device_list = g_slist_append(lib_ctx.device_list, l->data);
				}
				g_slist_free(dev_list);
			}
		}
		drivers++;
	}
}

static void destroy_device_instance(struct sr_dev_inst *dev)
{
	if (dev == NULL || dev->driver == NULL)
	{
		sr_err("destroy_device_instance() argument error.");
		return;
	}
	struct sr_dev_driver *driver_ins;
	driver_ins = dev->driver;

	if (driver_ins->dev_destroy)
		driver_ins->dev_destroy(dev);
	else if (driver_ins->dev_close)
		driver_ins->dev_close(dev);
}

static void close_device_instance(struct sr_dev_inst *dev)
{
	if (dev == NULL || dev->driver == NULL)
	{
		sr_err("close_device_instance() argument error.");
		return;
	}
	struct sr_dev_driver *driver_ins;
	driver_ins = dev->driver;

	if (driver_ins->dev_close)
		driver_ins->dev_close(dev);
}

static int open_device_instance(struct sr_dev_inst *dev)
{
	if (dev == NULL || dev->driver == NULL)
	{
		sr_err("open_device_instance() argument error.");
		return SR_ERR_ARG;
	}
	struct sr_dev_driver *driver_ins;
	driver_ins = dev->driver;

	if (driver_ins->dev_open)
	{
		sr_info("To open device, name:\"%s\"", dev->name);
		return driver_ins->dev_open(dev);
	}

	return SR_ERR_CALL_STATUS;
}

static gpointer post_event_proc(gpointer event)
{
	if (lib_ctx.event_callback != NULL)
	{
		lib_ctx.event_callback((int)((unsigned long)event));
	}

	pthread_mutex_lock(&lib_ctx.mutext);
	lib_ctx.callback_thread_count--;
	pthread_mutex_unlock(&lib_ctx.mutext);

	return NULL;
}

static void post_event_async(int event)
{
	pthread_mutex_lock(&lib_ctx.mutext);
	lib_ctx.callback_thread_count++;
	pthread_mutex_unlock(&lib_ctx.mutext);

	g_thread_unref(g_thread_new("callback_thread", post_event_proc, (gpointer)((unsigned long)event)));
}

static void send_event(int event)
{
	if (lib_ctx.event_callback != NULL)
	{
		lib_ctx.event_callback(event);
	}
}

static void unref_usb_device(gpointer dev)
{
	libusb_unref_device((libusb_device *)dev);
}

/**
 * Remember the connected USB devices, for poll_usb_devices().
 */
static void get_polled_usb_devices()
{
	struct libusb_device* array[MAX_DEVCIE_LIST_LENGTH];
	int num;
	int i;

	num = 0;
	ds_scan_all_device_list(lib_ctx.sr_ctx->libusb_ctx, (struct libusb_device **)array, MAX_DEVCIE_LIST_LENGTH, &num);

	pthread_mutex_lock(&lib_ctx.mutext);
	for (i = 0; i < num; i++){
		lib_ctx.polled_usb_devices = g_slist_append(lib_ctx.polled_usb_devices, array[i]);
	}
	pthread_mutex_unlock(&lib_ctx.mutext);
}

static void free_polled_usb_devices()
{
	pthread_mutex_lock(&lib_ctx.mutext);
	g_slist_free_full(lib_ctx.polled_usb_devices, unref_usb_device);
	lib_ctx.polled_usb_devices = NULL;
	pthread_mutex_unlock(&lib_ctx.mutext);
}

/**
 * Take the place of the hotplug events where libusb has none, as on Windows: report the USB
 * devices that came or went since the last call.
 */
static void poll_usb_devices()
{
	struct libusb_device* array[MAX_DEVCIE_LIST_LENGTH];
	int num;
	int i;
	int bAttached;
	GSList *l;
	GSList *next;

	// If the device of a running capture is gone, the capture ends by itself.
	if (ds_is_collecting()){
		return;
	}

	num = 0;
	if (ds_scan_all_device_list(lib_ctx.sr_ctx->libusb_ctx, (struct libusb_device **)array, MAX_DEVCIE_LIST_LENGTH, &num) != SR_OK){
		return;
	}

	bAttached = 0;

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.polled_usb_devices; l; l = next){
		next = l->next;
		for (i = 0; i < num && array[i] != l->data; i++);

		if (i == num){
			add_usb_event(l->data, USB_EV_HOTPLUG_DETTACH);
			libusb_unref_device(l->data);
			lib_ctx.polled_usb_devices = g_slist_delete_link(lib_ctx.polled_usb_devices, l);
		}
	}

	for (i = 0; i < num; i++){
		if (g_slist_find(lib_ctx.polled_usb_devices, array[i]) == NULL){
			add_usb_event(array[i], USB_EV_HOTPLUG_ATTACH);
			bAttached = 1;
			lib_ctx.polled_usb_devices = g_slist_append(lib_ctx.polled_usb_devices, libusb_ref_device(array[i]));
		}
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	for (i = 0; i < num; i++){
		libusb_unref_device(array[i]);
	}

	if (bAttached){
		xsleep(USB_DEVICE_START_TIME);
	}
}

/**
 * The caller gets a reference to the device.
 */
static struct libusb_device* get_new_attached_usb_device()
{
	struct libusb_device* array[MAX_DEVCIE_LIST_LENGTH];
	int num;
	int i;
	struct libusb_device* dev;

	dev = NULL;
	num = 0;
	ds_scan_all_device_list(lib_ctx.sr_ctx->libusb_ctx, (struct libusb_device **)array, MAX_DEVCIE_LIST_LENGTH, &num);

	pthread_mutex_lock(&lib_ctx.mutext);

	for (i = 0; i < num; i++){
		if (find_usb_device_instance(array[i]) == NULL){
			dev = array[i];
			break;
		}
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	for (i = 0; i < num; i++){
		if (array[i] != dev){
			libusb_unref_device(array[i]);
		}
	}

	if (dev == NULL){
		sr_info("Not found attached device.");
	}

	return dev;
}

/**
 * Whether the device is one that is waited for already. The caller has locked lib_ctx.mutext.
 */
static int is_detached_usb_device(struct libusb_device *usb_dev)
{
	GSList *l;

	for (l = lib_ctx.detached_usb_devices; l; l = l->next){
		if (((struct detached_usb_device *)l->data)->dev == usb_dev){
			return 1;
		}
	}
	return 0;
}

/**
 * The caller gets a reference to the device.
 */
static struct libusb_device* get_new_detached_usb_device()
{
    struct libusb_device* array[MAX_DEVCIE_LIST_LENGTH];
	int num;
	int i;
	GSList *l;
	int bFind;
	struct libusb_device* dev;
	struct sr_dev_inst *dev_ins;

	dev = NULL;
	num = 0;
	ds_scan_all_device_list(lib_ctx.sr_ctx->libusb_ctx, (struct libusb_device **)array, MAX_DEVCIE_LIST_LENGTH, &num);

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next)
	{	
		bFind = 0;
		dev_ins = l->data;

		if (dev_ins->dev_type != DEV_TYPE_USB || is_detached_usb_device(get_usb_device(dev_ins))){
			continue;
		}

		for (i = 0; i < num; i++){
			if (get_usb_device(dev_ins) == array[i]){
				bFind = 1;
				break;
			}			
		}

		if (bFind == 0){
			dev = libusb_ref_device(get_usb_device(dev_ins));
			break;
		}
	}		

	pthread_mutex_unlock(&lib_ctx.mutext);

	for (i = 0; i < num; i++){
		libusb_unref_device(array[i]);
	}

	if (dev == NULL){
		sr_info("Not found detached device.");
	}

	return dev;
}

/**
 * Devices in the list that are not connected now get the usual time to come back, as after a loose
 * contact. Then they are removed.
 */
static void wait_for_missing_usb_devices()
{
	struct libusb_device* array[MAX_DEVCIE_LIST_LENGTH];
	int num;
	int i;
	GSList *l;
	GSList *missing;

	num = 0;
	if (ds_scan_all_device_list(lib_ctx.sr_ctx->libusb_ctx, (struct libusb_device **)array, MAX_DEVCIE_LIST_LENGTH, &num) != SR_OK){
		return;
	}

	missing = NULL;

	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next){
		struct libusb_device *usb_dev = get_usb_device(l->data);

		for (i = 0; i < num && array[i] != usb_dev; i++);

		if (usb_dev != NULL && i == num && !is_detached_usb_device(usb_dev)){
			missing = g_slist_append(missing, libusb_ref_device(usb_dev));
		}
	}

	pthread_mutex_unlock(&lib_ctx.mutext);

	for (l = missing; l; l = l->next){
		process_usb_detached(l->data);
	}

	g_slist_free_full(missing, unref_usb_device);

	for (i = 0; i < num; i++){
		libusb_unref_device(array[i]);
	}
}

SR_PRIV int post_message_callback(int msg)
{
	send_event(msg);
	return SR_OK;
}

SR_PRIV void xsleep(int ms)
{
#ifdef _WIN32
	Sleep(ms);
#else
	usleep(ms * 1000);
#endif
}

/**-------------------private function end---------------*/

SR_PRIV void ds_set_last_error(int error)
{
	lib_ctx.last_error = error;
}

SR_API int ds_get_last_error()
{
	return lib_ctx.last_error;
}

SR_API int ds_reload_device_list()
{
	sr_info("Reload device list.");

	if (lib_ctx.sr_ctx == NULL)
	{
		return SR_ERR_CALL_STATUS;
	}

	lib_ctx.is_reloading_list = 1;
	lib_ctx.is_delay_destory_actived_device = 0;
	free_detached_usb_devices();
	process_attach_event(0);
	wait_for_missing_usb_devices();
	lib_ctx.is_reloading_list = 0;

	return SR_OK;
}

SR_API int ds_close_all_device()
{
	sr_info("Close all device.");

	GSList *l;
	struct sr_dev_inst *dev;

	// A capture has transfers under way, and needs the open device to end.
	if (ds_is_collecting()){
		ds_stop_collect();
	}

	g_mutex_lock(&lib_ctx.device_mutex);
	pthread_mutex_lock(&lib_ctx.mutext);

	for (l = lib_ctx.device_list; l; l = l->next)
	{
		dev = l->data;
		if (dev->dev_type == DEV_TYPE_USB){
			close_device_instance(dev);
		}	
	}

	pthread_mutex_unlock(&lib_ctx.mutext);
	g_mutex_unlock(&lib_ctx.device_mutex);

	return SR_OK;
}
