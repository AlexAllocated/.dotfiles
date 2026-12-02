/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPATIAL_FILTER_H
#define SPATIAL_FILTER_H
#include "bridge.h"
struct pw_loop;
struct sp_filter;
struct sp_filter *sp_filter_create(struct pw_loop *loop, const char *identity, struct sp_bridge *bridge);
void sp_filter_destroy(struct sp_filter *filter);
int sp_filter_failed(struct sp_filter *filter);
void sp_filter_publish_state(struct sp_filter *filter, int active);
int sp_filter_tracking(struct sp_filter *filter);
unsigned sp_filter_recenter(struct sp_filter *filter);
void sp_filter_publish_tracking(struct sp_filter *filter, const char *state);
#endif
