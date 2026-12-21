// SPDX-License-Identifier: GPL-2.0
/* usb-urb.c is part of the DVB USB library.
 *
 * Copyright (C) 2004-6 Patrick Boettcher (patrick.boettcher@posteo.de)
 * see dvb-usb-init.c for copyright information.
 *
 * This file keeps functions for initializing and handling the
 * BULK and ISOC USB data transfers in a generic way.
 * Can be used for DVB-only and also, that's the plan, for
 * Hybrid USB devices (analog and DVB).
 */
#include "dvb_usb_common.h"

/* URB stuff for streaming */

int usb_urb_reconfig(struct usb_data_stream *stream,
		struct usb_data_stream_properties *props);

struct dvb_usb_urb {
	struct usb_data_stream *stream;
	struct urb *urb;
	struct work_struct resubmit_work;

	/* The first URB owns recovery for the entire bulk endpoint. */
	struct delayed_work recovery;
	struct mutex lock;
	atomic_t pending;
	bool running;
	bool monitor;
	bool missing;
	unsigned long next_check;
	unsigned long last_ts;
	unsigned long next_warning;
	unsigned int failures;
};

static bool usb_urb_terminal_error(int ret)
{
	return ret == -ENODEV || ret == -ESHUTDOWN || ret == -ENOENT ||
	       ret == -ECONNRESET || ret == -EPERM;
}

static void usb_urb_resubmit_work(struct work_struct *work)
{
	struct dvb_usb_urb *request = container_of(work, struct dvb_usb_urb,
						   resubmit_work);
	int ret;

	ret = usb_submit_urb(request->urb, GFP_KERNEL);
	if (ret && !usb_urb_terminal_error(ret))
		dev_err_ratelimited(&request->stream->udev->dev,
				    "stream URB resubmit failed: %d\n", ret);
}

static void usb_bulk_error(struct dvb_usb_urb *queue, struct urb *urb,
			   int ret, const char *phase)
{
	if (usb_urb_terminal_error(ret) || !READ_ONCE(queue->running) ||
	    atomic_xchg(&queue->pending, 1))
		return;

	dev_warn_ratelimited(&queue->stream->udev->dev,
			     "bulk ep=%02x %s failed=%d bytes=%d/%d, scheduling recovery\n",
			     queue->stream->props.endpoint, phase, ret,
			     urb->actual_length, urb->transfer_buffer_length);
	schedule_delayed_work(&queue->recovery,
			      msecs_to_jiffies(100 << READ_ONCE(queue->failures)));
}

static bool usb_bulk_has_ts(const u8 *buf, int len)
{
	int i;

	if (len == 188 || len == 376)
		return buf[0] == 0x47 && (len == 188 || buf[188] == 0x47);

	for (i = 0; i < 188 && i + 376 < len; i++)
		if (buf[i] == 0x47 && buf[i + 188] == 0x47 &&
		    buf[i + 376] == 0x47)
			return true;
	return false;
}

/* Caller serializes feed changes. Filtered streams may legitimately be idle. */
bool dvb_usbv2_ts_missing(struct dvb_usb_adapter *adap, bool locked)
{
	struct usb_data_stream *stream = &adap->stream;
	struct dvb_usb_urb *queue;
	unsigned long now = jiffies;

	if (!stream->urbs_initialized || stream->props.type != USB_BULK)
		return false;
	queue = stream->urb_list[0]->context;
	if (!locked || adap->pid_filtering || !READ_ONCE(queue->running) ||
	    atomic_read(&queue->pending)) {
		WRITE_ONCE(queue->monitor, false);
		return false;
	}
	if (!READ_ONCE(queue->monitor)) {
		WRITE_ONCE(queue->last_ts, now);
		queue->missing = false;
		WRITE_ONCE(queue->monitor, true);
		return false;
	}
	if (!time_after_eq(now, READ_ONCE(queue->last_ts) + 3 * HZ)) {
		if (queue->missing)
			dev_info_ratelimited(&stream->udev->dev,
					     "adapter=%d ep=%02x MPEG-TS sync restored\n",
					     adap->dvb_adap.num, stream->props.endpoint);
		queue->missing = false;
		return false;
	}
	if (queue->missing && !time_after_eq(now, queue->next_check))
		return false;

	if (!queue->missing || time_after_eq(now, queue->next_warning)) {
		dev_warn_ratelimited(&stream->udev->dev,
				     "adapter=%d ep=%02x locked without MPEG-TS sync for at least 3s, checking route\n",
				     adap->dvb_adap.num, stream->props.endpoint);
		queue->next_warning = now + 30 * HZ;
	}
	queue->missing = true;
	queue->next_check = now + 3 * HZ;
	return true;
}
EXPORT_SYMBOL_GPL(dvb_usbv2_ts_missing);

static void usb_bulk_complete(struct urb *urb)
{
	struct dvb_usb_urb *request = urb->context;
	struct usb_data_stream *stream = request->stream;
	struct dvb_usb_urb *queue = stream->urb_list[0]->context;
	int len = urb->actual_length;
	int ret;

	if (!READ_ONCE(queue->running) || atomic_read(&queue->pending))
		return;
	if (urb->status || len < 0 || len > urb->transfer_buffer_length) {
		usb_bulk_error(queue, urb, urb->status ?: -EOVERFLOW, "completion");
		return;
	}
	if (len) {
		/* A submitted queue can still stall on its first transfer. */
		if (READ_ONCE(queue->failures))
			WRITE_ONCE(queue->failures, 0);
		if (READ_ONCE(queue->monitor) &&
		    usb_bulk_has_ts(urb->transfer_buffer, len))
			WRITE_ONCE(queue->last_ts, jiffies);
		stream->complete(stream, urb->transfer_buffer, len);
	}
	ret = usb_submit_urb(urb, GFP_ATOMIC);
	if (ret)
		usb_bulk_error(queue, urb, ret, "resubmit");
}

static void usb_urb_complete(struct urb *urb)
{
	struct dvb_usb_urb *request = urb->context;
	struct usb_data_stream *stream = request->stream;
	int i, ret;
	u8 *b;

	switch (urb->status) {
	case 0:         /* success */
	case -ETIMEDOUT:    /* NAK */
		break;
	case -ECONNRESET:   /* kill */
	case -ENOENT:
	case -ESHUTDOWN:
	case -ENODEV:
		return;
	default:        /* error */
		dev_dbg_ratelimited(&stream->udev->dev,
				"%s: urb completion failed=%d\n",
				__func__, urb->status);
		break;
	}

	b = (u8 *) urb->transfer_buffer;
	for (i = 0; i < urb->number_of_packets; i++) {
		if (urb->iso_frame_desc[i].status != 0)
			dev_dbg(&stream->udev->dev,
					"%s: iso frame descriptor has an error=%d\n",
					__func__,
					urb->iso_frame_desc[i].status);
		else if (urb->iso_frame_desc[i].actual_length > 0)
			stream->complete(stream,
				b + urb->iso_frame_desc[i].offset,
				urb->iso_frame_desc[i].actual_length);

		urb->iso_frame_desc[i].status = 0;
		urb->iso_frame_desc[i].actual_length = 0;
	}
	ret = usb_submit_urb(urb, GFP_ATOMIC);
	if (ret && !usb_urb_terminal_error(ret))
		schedule_work(&request->resubmit_work);
}

static void usb_urb_drain(struct usb_data_stream *stream)
{
	int i;

	for (i = 0; i < stream->urbs_submitted; i++) {
		struct urb *urb = stream->urb_list[i];
		struct dvb_usb_urb *request = urb->context;

		/* Drain completions and block worker resubmission until it exits. */
		usb_poison_urb(urb);
		cancel_work_sync(&request->resubmit_work);
		usb_unpoison_urb(urb);
	}
	stream->urbs_submitted = 0;
}

static int usb_urb_submit_all(struct usb_data_stream *stream)
{
	int i, ret;

	for (i = 0; i < stream->urbs_initialized; i++) {
		ret = usb_submit_urb(stream->urb_list[i], GFP_ATOMIC);
		if (ret)
			return ret;
		stream->urbs_submitted++;
	}
	return 0;
}

static void usb_bulk_recover(struct work_struct *work)
{
	struct dvb_usb_urb *queue = container_of(to_delayed_work(work),
						struct dvb_usb_urb, recovery);
	struct usb_data_stream *stream = queue->stream;
	struct usb_device *udev = stream->udev;
	const char *stage = "clear halt";
	int ret;

	mutex_lock(&queue->lock);
	if (!queue->running)
		goto out;
	/* PM and disconnect can hold the device lock while draining us. */
	if (!device_trylock(&udev->dev)) {
		schedule_delayed_work(&queue->recovery, msecs_to_jiffies(100));
		goto out;
	}
	if (udev->state != USB_STATE_CONFIGURED)
		goto unlock;

	usb_urb_drain(stream);
	WRITE_ONCE(queue->monitor, false);
	WRITE_ONCE(queue->failures, min(queue->failures + 1, 5U));
	ret = usb_clear_halt(udev, queue->urb->pipe);
	if (!ret) {
		stage = "resubmit";
		atomic_set(&queue->pending, 0);
		ret = usb_urb_submit_all(stream);
		if (ret) {
			atomic_set(&queue->pending, 1);
			usb_urb_drain(stream);
		}
	}
	if (!ret) {
		dev_info_ratelimited(&udev->dev, "bulk ep=%02x restarted (%d URBs)\n",
				     stream->props.endpoint, stream->urbs_submitted);
	} else if (!usb_urb_terminal_error(ret)) {
		unsigned int retry_ms = 250 << queue->failures;

		dev_warn_ratelimited(&udev->dev,
				     "bulk ep=%02x %s failed=%d, retry in %u ms\n",
				     stream->props.endpoint, stage, ret, retry_ms);
		mod_delayed_work(system_wq, &queue->recovery,
				 msecs_to_jiffies(retry_ms));
	}
unlock:
	device_unlock(&udev->dev);
out:
	mutex_unlock(&queue->lock);
}

int usb_urb_killv2(struct usb_data_stream *stream)
{
	struct dvb_usb_urb *queue;

	if (!stream->urbs_initialized)
		return 0;
	queue = stream->urb_list[0]->context;
	mutex_lock(&queue->lock);
	WRITE_ONCE(queue->running, false);
	usb_urb_drain(stream);
	mutex_unlock(&queue->lock);
	/* No completion can enqueue new work after the drain. */
	cancel_delayed_work_sync(&queue->recovery);
	return 0;
}

int usb_urb_submitv2(struct usb_data_stream *stream,
		struct usb_data_stream_properties *props)
{
	struct dvb_usb_urb *queue;
	int ret;

	if (props) {
		ret = usb_urb_reconfig(stream, props);
		if (ret < 0)
			return ret;
	}
	if (!stream->urbs_initialized)
		return -EINVAL;

	queue = stream->urb_list[0]->context;
	mutex_lock(&queue->lock);
	if (queue->running) {
		mutex_unlock(&queue->lock);
		return -EBUSY;
	}
	queue->failures = 0;
	WRITE_ONCE(queue->monitor, false);
	atomic_set(&queue->pending, 0);
	WRITE_ONCE(queue->running, true);
	ret = usb_urb_submit_all(stream);
	if (ret) {
		WRITE_ONCE(queue->running, false);
		usb_urb_drain(stream);
	}
	mutex_unlock(&queue->lock);
	if (ret) {
		cancel_delayed_work_sync(&queue->recovery);
		if (props)
			dev_err_ratelimited(&stream->udev->dev,
					    "stream submission failed=%d\n", ret);
	}
	return ret;
}

static int usb_urb_free_urbs(struct usb_data_stream *stream)
{
	int i;

	usb_urb_killv2(stream);

	for (i = stream->urbs_initialized - 1; i >= 0; i--) {
		struct urb *urb = stream->urb_list[i];

		kfree(urb->context);
		usb_free_urb(urb);
		stream->urb_list[i] = NULL;
	}
	stream->urbs_initialized = 0;

	return 0;
}

static struct urb *usb_urb_alloc(struct usb_data_stream *stream, int frames)
{
	struct dvb_usb_urb *request;
	struct urb *urb;

	request = kzalloc(sizeof(*request), GFP_KERNEL);
	if (!request)
		return NULL;

	urb = usb_alloc_urb(frames, GFP_KERNEL);
	if (!urb) {
		kfree(request);
		return NULL;
	}

	if (!stream->urbs_initialized) {
		mutex_init(&request->lock);
		INIT_DELAYED_WORK(&request->recovery, usb_bulk_recover);
	}
	request->stream = stream;
	request->urb = urb;
	INIT_WORK(&request->resubmit_work, usb_urb_resubmit_work);
	urb->context = request;
	return urb;
}

static int usb_urb_alloc_bulk_urbs(struct usb_data_stream *stream)
{
	int i;

	/* allocate the URBs */
	for (i = 0; i < stream->props.count; i++) {
		dev_dbg(&stream->udev->dev, "%s: alloc urb=%d\n", __func__, i);
		stream->urb_list[i] = usb_urb_alloc(stream, 0);
		if (!stream->urb_list[i]) {
			dev_dbg(&stream->udev->dev, "%s: failed\n", __func__);
			usb_urb_free_urbs(stream);
			return -ENOMEM;
		}
		usb_fill_bulk_urb(stream->urb_list[i],
				stream->udev,
				usb_rcvbulkpipe(stream->udev,
						stream->props.endpoint),
				stream->buf_list[i],
				stream->props.u.bulk.buffersize,
				usb_bulk_complete, stream->urb_list[i]->context);

		stream->urbs_initialized++;
	}
	return 0;
}

static int usb_urb_alloc_isoc_urbs(struct usb_data_stream *stream)
{
	int i, j;

	/* allocate the URBs */
	for (i = 0; i < stream->props.count; i++) {
		struct urb *urb;
		int frame_offset = 0;
		dev_dbg(&stream->udev->dev, "%s: alloc urb=%d\n", __func__, i);
		stream->urb_list[i] = usb_urb_alloc(stream,
				stream->props.u.isoc.framesperurb);
		if (!stream->urb_list[i]) {
			dev_dbg(&stream->udev->dev, "%s: failed\n", __func__);
			usb_urb_free_urbs(stream);
			return -ENOMEM;
		}

		urb = stream->urb_list[i];

		urb->dev = stream->udev;
		urb->complete = usb_urb_complete;
		urb->pipe = usb_rcvisocpipe(stream->udev,
				stream->props.endpoint);
		urb->transfer_flags = URB_ISO_ASAP;
		urb->interval = stream->props.u.isoc.interval;
		urb->number_of_packets = stream->props.u.isoc.framesperurb;
		urb->transfer_buffer_length = stream->props.u.isoc.framesize *
				stream->props.u.isoc.framesperurb;
		urb->transfer_buffer = stream->buf_list[i];

		for (j = 0; j < stream->props.u.isoc.framesperurb; j++) {
			urb->iso_frame_desc[j].offset = frame_offset;
			urb->iso_frame_desc[j].length =
					stream->props.u.isoc.framesize;
			frame_offset += stream->props.u.isoc.framesize;
		}

		stream->urbs_initialized++;
	}
	return 0;
}

static int usb_free_stream_buffers(struct usb_data_stream *stream)
{
	if (stream->state & USB_STATE_URB_BUF) {
		while (stream->buf_num) {
			stream->buf_num--;
			kfree(stream->buf_list[stream->buf_num]);
		}
	}

	stream->state &= ~USB_STATE_URB_BUF;

	return 0;
}

static int usb_alloc_stream_buffers(struct usb_data_stream *stream, int num,
				    unsigned long size)
{
	stream->buf_num = 0;
	stream->buf_size = size;

	dev_dbg(&stream->udev->dev,
			"%s: all in all I will use %lu bytes for streaming\n",
			__func__,  num * size);

	for (stream->buf_num = 0; stream->buf_num < num; stream->buf_num++) {
		stream->buf_list[stream->buf_num] = kzalloc(size, GFP_KERNEL);
		if (!stream->buf_list[stream->buf_num]) {
			dev_dbg(&stream->udev->dev, "%s: alloc buf=%d failed\n",
					__func__, stream->buf_num);
			usb_free_stream_buffers(stream);
			return -ENOMEM;
		}

		dev_dbg(&stream->udev->dev, "%s: alloc buf=%d %p (dma %llu)\n",
				__func__, stream->buf_num,
				stream->buf_list[stream->buf_num],
				(long long)stream->dma_addr[stream->buf_num]);
		stream->state |= USB_STATE_URB_BUF;
	}

	return 0;
}

int usb_urb_reconfig(struct usb_data_stream *stream,
		struct usb_data_stream_properties *props)
{
	int buf_size;

	if (!props)
		return 0;

	/* check allocated buffers are large enough for the request */
	if (props->type == USB_BULK) {
		buf_size = props->u.bulk.buffersize;
	} else if (props->type == USB_ISOC) {
		buf_size = props->u.isoc.framesize * props->u.isoc.framesperurb;
	} else {
		dev_err(&stream->udev->dev, "%s: invalid endpoint type=%d\n",
				KBUILD_MODNAME, props->type);
		return -EINVAL;
	}

	if (stream->buf_num < props->count || stream->buf_size < buf_size) {
		dev_err(&stream->udev->dev,
				"%s: cannot reconfigure as allocated buffers are too small\n",
				KBUILD_MODNAME);
		return -EINVAL;
	}

	/* check if all fields are same */
	if (stream->urbs_initialized == props->count &&
			stream->props.type == props->type &&
			stream->props.count == props->count &&
			stream->props.endpoint == props->endpoint) {
		if (props->type == USB_BULK &&
				props->u.bulk.buffersize ==
				stream->props.u.bulk.buffersize)
			return 0;
		else if (props->type == USB_ISOC &&
				props->u.isoc.framesperurb ==
				stream->props.u.isoc.framesperurb &&
				props->u.isoc.framesize ==
				stream->props.u.isoc.framesize &&
				props->u.isoc.interval ==
				stream->props.u.isoc.interval)
			return 0;
	}

	dev_dbg(&stream->udev->dev, "%s: re-alloc urbs\n", __func__);

	usb_urb_free_urbs(stream);
	memcpy(&stream->props, props, sizeof(*props));
	if (props->type == USB_BULK)
		return usb_urb_alloc_bulk_urbs(stream);
	else if (props->type == USB_ISOC)
		return usb_urb_alloc_isoc_urbs(stream);

	return 0;
}

int usb_urb_initv2(struct usb_data_stream *stream,
		const struct usb_data_stream_properties *props)
{
	int ret;

	if (!stream || !props)
		return -EINVAL;

	memcpy(&stream->props, props, sizeof(*props));

	if (!stream->complete) {
		dev_err(&stream->udev->dev,
				"%s: there is no data callback - this doesn't make sense\n",
				KBUILD_MODNAME);
		return -EINVAL;
	}

	switch (stream->props.type) {
	case USB_BULK:
		ret = usb_alloc_stream_buffers(stream, stream->props.count,
				stream->props.u.bulk.buffersize);
		if (ret < 0)
			return ret;

		return usb_urb_alloc_bulk_urbs(stream);
	case USB_ISOC:
		ret = usb_alloc_stream_buffers(stream, stream->props.count,
				stream->props.u.isoc.framesize *
				stream->props.u.isoc.framesperurb);
		if (ret < 0)
			return ret;

		return usb_urb_alloc_isoc_urbs(stream);
	default:
		dev_err(&stream->udev->dev,
				"%s: unknown urb-type for data transfer\n",
				KBUILD_MODNAME);
		return -EINVAL;
	}
}

int usb_urb_exitv2(struct usb_data_stream *stream)
{
	usb_urb_free_urbs(stream);
	usb_free_stream_buffers(stream);

	return 0;
}
