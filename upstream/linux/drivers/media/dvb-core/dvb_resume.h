/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DVB_RESUME_H
#define DVB_RESUME_H

struct dvb_frontend;

int dvb_frontend_retry_resume(struct dvb_frontend *fe);

#endif
