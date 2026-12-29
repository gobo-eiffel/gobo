/*
	description:

		"C functions used to implement SCOOP facilities"

	system: "Gobo Eiffel Compiler"
	copyright: "Copyright (c) 2023-2026, Eric Bezault and others"
	license: "MIT License"
*/

#ifndef GE_SCOOP_H
#define GE_SCOOP_H
#if defined(_MSC_VER) && (_MSC_VER >= 1020)
#pragma once
#endif

#ifdef GE_USE_SCOOP

#ifndef GE_EIFFEL_H
#include "ge_eiffel.h"
#endif
#ifndef GE_EXCEPTION_H
#include "ge_exception.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A context keeps track of information about the execution of the thread,
 * like the execution trace, exception manager, once-per-thread status and 
 * results, etc.
 * 
 * In SCOOP, objects are part of SCOOP regions. A region can be active or
 * passive. If it's active, a SCOOP processor is associated with it. It
 * will execute features on objects belonging to this region. In the current
 * implementation a SCOOP processor is a thread, and therefore it has a
 * context. A passive region has no processor associated with it. The features
 * of its objects are executed by processor of another region on its behalf.
 * When a separate call is synchronous, the feature of the call may also
 * be executed by the processor of the caller, on behalf of the callee's
 * processor. This is known as impersonation.
 * 
 * The thread currently associated with a region is the thread that currently
 * executes calls whose targets belong to this region. This thread might be
 * the thread associated with the processor of this region, or the thread
 * associated with the processor of another region which executes the calls
 * on its behalf (see above).
 * 
 * A SCOOP region will contain sessions, which are sequences of separate
 * calls to be executed on objects of this region, and whose callers are
 * from the same region (different from the current region).
 */

/*
 * Struct for synchronization.
 * 
 * - `wait` indicates whether there is a need to wait for synchronization.
 *   It can be set by any thread and is protected by `mutex`.
 * 
 * - `mutex` and `condition_variable` are used to wait for synchronization.
 */
typedef volatile struct {
	uint8_t volatile wait;
	EIF_MUTEX_TYPE* volatile mutex;
	EIF_COND_TYPE* volatile condition_variable;
} GE_scoop_synchronization;

/*
 * Struct for separate calls.
 *
 * - `caller` is the region of the caller of the call.
 *   Needed only for synchronous Eiffel calls and by the debugger. Otherwise it is
 *   kept NULL so that it can be garbage collected by the GC if needed.
 * 
 * - `is_synchronous` indicates whether the caller has to wait for the call to be
 *   executed. It can be because the region of the callee is passive, or if the call
 *   is a query, or if one of its arguments is locked.
 * 
 * - `synchronization` is used to establish synchronization.
 * 
 * - `session` is used when the region of a separate argument was already locked
 *    by the region of the caller. The current call will execute the calls of
 *    this session (`execute` is null in this case).
 * 
 * - `execute` is the feature to be executed. It can be null in case of a synchronization
 *   call.
 * 
 * - `next` is the next call to be executed in the enclosing session.
 *   It is set by the thread associated with the caller. It is accessed and cleared
 *   by the thread associated with the callee. It is protected by `mutex` of the
 *   enclosing session.
 * 
 * - `caller_class_name`, `caller_feature_name`, `caller_filename`, `caller_line`
 *   and `caller_column` are information about where this call was created.
 *   `caller_class_name` and `caller_feature_name` are never NULL.
 *   `caller_filename` can be NULL if there is no filename associated with
 *   `caller_class_name`.
 *
 * - `callee_class_name` and `callee_feature_name` are information about the called
 *   routine. They can both be NULL.
 */
typedef volatile struct GE_scoop_call_struct GE_scoop_call;
typedef volatile struct GE_scoop_session_struct GE_scoop_session;
struct GE_scoop_call_struct {
	GE_scoop_region* volatile caller;
	uint8_t volatile is_synchronous;
	GE_scoop_synchronization* volatile synchronization;
	GE_scoop_session* volatile session;
	void (*volatile execute)(GE_context*, GE_scoop_session*, GE_scoop_call*);
	GE_scoop_call* volatile next;
#ifdef GE_DEBUG_MODE
	const char* volatile callee_class_name;
	const char* volatile callee_feature_name;
	const char* volatile caller_class_name;
	const char* volatile caller_feature_name;
	const char* volatile caller_filename;
	uint32_t volatile caller_line;
	uint32_t volatile caller_column;
#endif
};

/*
 * Struct for separate sessions (i.e. separate call queues).
 *
 * - `caller` is the region from where the calls are done.
 *   Only in debug mode: we don't want to prevent the caller region from being garbage
 *   collected when there are still pending SCOOP sessions created from this region.
 * 
 * - `callee` is the region of the targets of the calls.
 * 
 * - `is_callback`: is current session a special session for potential callbacks.
 * 
 * - `is_synchronized` indicates whether `callee' synchronously triggered (directly
 *   or indirectly) the calls of this session. Needed in case of callbacks. It is
 *   not protected by a mutex.
 * 
 * - `is_open` is the number of times this session is being open. When 0, no more calls
 *   will be added. It is protected by `mutex'.
 * 
 * - `is_submitted` indicates whether this session has been submitted for execution
 *   to the processor of its callee's region. It can be set by any thread and
 *   is protected by `mutex'.
 * 
 * - `is_running` indicates whether the processor of its callee's region (or another
 *   processor on its behalf) is currently executing the calls of this session, or
 *   if this session has been marked for being the next one that the processor should
 *   execute (if it's not currently executing a session). It is protected by
 *   `mutex` of the enclosing region.
 * 
 * - `was_eiffel_called` indicates whether some Eiffel code has been called as part
 *   of this session. It is protected by `mutex'. It can be set by any thread and
 *   is protected by `mutex'.
 * 
 * - `no_wait_condition_notification` indicates whether no wait condition notification
 *   should be sent when closing this session. It is protected by `mutex'.
 * 
 * - `nested_parent`, if not null, is a locked session within which the current session
 *   is nested. Not protected, set when opened and never modified after that.
 *
 * - `nested_child`, if not null, is a locked session which is nested within the current
 *   session. Protected by `mutex`.
 * 
 * - `next_locked_session` is used to keep together sessions locked by the enclosing
 *   (caller) region. It is set and accessed by the thread currently associated with
 *   the region of the caller, and therefore it is not protected by a mutex.
 * 
 * - `next_sibling_session` is used to keep together sesssions which are part of the
 *   same multisession (e.g. feature with several separate arguments). They form a
 *   cycle. It is set by the thread currently associated with the region of the caller
 *   when opening the sessions (see `GE_scoop_session_open`) and then never modified.
 *   Therefore it is not protected by a mutex.
 * 
 * - `previous` and `next` are used to keep together sessions to be executed on objects
 *   of the same enclosing region. They can be set by any thread, and are protected by
 *   `mutex` of the enclosing region.
 * 
 * - `first_call` and `last_call` are the sequence of calls to be executed on objects
 *   of enclosing region. They are set by the thread associated with the caller. They
 *   are accessed and cleared by the thread associated with the callee. They are
 *   protected by `mutex`.
 * 
 * - `mutex` is used to protect access to `is_open`, `is _submitted`, `is_running`,
 *   `was_eiffel_called`, `first_call`, `last_call`, and `next` of the enclosed calls.
 * 
 * - `condition_variable` is used to wait for new calls to be added while this sesssion
 *   is being executed. It is protected by `mutex`.
 * 
 * - `variable_name`, `class_name`, `feature_name`, `filename`, `line` and `column` are
 *   information about where this session was created. `variable_name`, `class_name` and
 *   `feature_name` are never NULL. `filename` can be NULL if there is no filename
 *   associated with `class_name`.
 */
struct GE_scoop_session_struct {
#ifdef GE_DEBUG_MODE
	GE_scoop_region* volatile caller;
#endif
	GE_scoop_region* volatile callee;
	uint8_t volatile is_callback;
	uint8_t volatile is_synchronized;
	uint32_t volatile is_open;
	uint8_t volatile is_submitted;
	uint8_t volatile is_running;
	uint8_t volatile was_eiffel_called;
	uint8_t volatile no_wait_condition_notification;
	GE_scoop_session* volatile nested_parent;
	GE_scoop_session* volatile nested_child;
	GE_scoop_session* volatile next_locked_session;
	GE_scoop_session* volatile next_sibling_session;
	GE_scoop_session* volatile previous;
	GE_scoop_session* volatile next;
	GE_scoop_call* volatile first_call;
	GE_scoop_call* volatile last_call;
	EIF_MUTEX_TYPE* volatile mutex;
	EIF_COND_TYPE* volatile condition_variable;
#ifdef GE_DEBUG_MODE
	const char* volatile variable_name;
	const char* volatile class_name;
	const char* volatile feature_name;
	const char* volatile filename;
	uint32_t volatile line;
	uint32_t volatile column;
#endif
};

/*
 * Struct for a SCOOP region and its processor if any.
 *
 * - `id` is the region id, used in 'ISE_SCOOP_RUNTIME.region_id'.
 * 
 * - `context` contains information about the thread associated with current 
 *   region. May be null in case of a passive region not currently handled by
 *   the caller's processor.
 * 
 * - `is_passive` indicates whether current region is passive (with no associated
 *   processor) or not.
 * 
 * - `exception_manager` is the exception manager object which belongs to
 *   current region.
 * 
 * - `process_onces` is a cache for status and results of onces-per-process.
 * 
 * - `thread_onces` are status and results of onces-per-thread for current region.
 * 
 * - `is_impersonation_allowed` indicates whether the processor of another
 *   region can execute features on objects of current region on its behalf.
 *   It is protected by `mutex`.
 * 
 * - `is_dirty` indicates whether an unhandled exception has been raised when
 *   executing features on objects of current region.
 *
 * - `progagate_exception` indicates whether an exception raised when
 *   executing features on objects of current region should be propagated
 *   to the caller's region (e.g. in case of synchronous calls).
 * 
 * - `keep_alive` makes sure that this region will not be garbage collected
 *   when there are still sessions to be executed. It can be set by any thread
 *   and is protected by `mutex`.
 * 
 * - `first_locked_session` (and their `next_locked_session`s) are the sessions
 *   on regions currently locked by current (caller) region. They are set and
 *   accessed by the thread currently associated with current region and therefore
 *   they are not protected by a mutex.
 * 
 * - `first_session` and `last_session` are the sequence of sessions to be
 *   executed on objects of current region. They can be set by any thread and are
 *   protected by `mutex`.
 * 
 * - `first_precondition` and `last_precondition` are the other regions whose
 *   preconditions are waiting for some activity of current region. They are set
 *   by the thread associated with the caller, and are protected by `mutex`.
 * 
 * - `mutex` is used to protect access to `is_impersonation_allowed`, `keep_alive`,
 *   `first_session`, `last_session`, `first_precondition`, `last_precondition`,
 *   and `is_running`, `next` and `previous` of the enclosed sessions.
 * 
 * - `condition_variable` is used to wait for new sessions to be added or promoted.
 *   It is protected by `mutex`.
 * 
 * - `precondition_mutex` and `precondition_condition_variable` are used to wait
 *   for some activity on the other regions before trying to evaluate a wait
 *   precondition again on the current region.
 * 
 * - `class_name`, `feature_name`, `filename`, `line` and `column` are information
 *   about where this region was created. `class_name` and `feature_name`
 *   are never NULL. `filename` can be NULL if there is no filename associated with
 *   `class_name`.
 */
typedef volatile struct GE_scoop_precondition_struct GE_scoop_precondition;
struct GE_scoop_region_struct {
#ifdef GE_USE_SCOOP_REGION_ID
	EIF_SCP_PID volatile id;
#endif
	GE_context* volatile context;
	uint8_t volatile is_passive;
	EIF_REFERENCE volatile exception_manager;
	GE_onces* volatile process_onces;
	GE_onces* volatile thread_onces;
	uint8_t volatile is_impersonation_allowed;
	uint8_t volatile is_dirty;
	uint8_t volatile progagate_exception;
	GE_scoop_region** volatile keep_alive;
	GE_scoop_session* volatile first_locked_session;
	GE_scoop_session* volatile first_session;
	GE_scoop_session* volatile last_session;
	GE_scoop_precondition* volatile first_precondition;
	GE_scoop_precondition* volatile last_precondition;
	EIF_MUTEX_TYPE* volatile mutex;
	EIF_COND_TYPE* volatile condition_variable;
	EIF_MUTEX_TYPE* volatile precondition_mutex;
	EIF_COND_TYPE* volatile precondition_condition_variable;
#ifdef GE_DEBUG_MODE
	const char* volatile class_name;
	const char* volatile feature_name;
	const char* volatile filename;
	uint32_t volatile line;
	uint32_t volatile column;
#endif
};

/* Struct for SCOOP waiting precondition. */
struct GE_scoop_precondition_struct {
	GE_scoop_region* volatile caller; /* Region of the caller of the precondition. */
	GE_scoop_precondition* volatile next; /* Protected by `mutex' of enclosing region. */
};

/* 
 * Increment number SCOOP sessions.
 *
 * Thread-safe.
 * Protected by:
 * - `GE_scoop_sessions_count_mutex`
 */
extern uint32_t GE_increment_scoop_sessions_count(void);

/* 
 * Decrement number SCOOP sessions.
 *
 * Thread-safe.
 * Protected by:
 * - `GE_scoop_sessions_count_mutex`
 * - `mutex` of main region
 */
extern uint32_t GE_decrement_scoop_sessions_count(void);

/*
 * New of SCOOP region.
 */
extern GE_scoop_region* GE_new_scoop_region(GE_context* a_context, uint8_t a_is_passive);

/* 
 * Create (or reuse an existing) SCOOP session to register calls from
 * `a_caller' to be executed by `a_callee'.
 * Return NULL if `a_caller' and `a_callee' are the same SCOOP region.
 * If not NULL, update the value of `is_open` of the returned session.
 * `a_sibling`, if not null, the one of the sessions which is part of
 * the same multisession (e.g. feature with several separate arguments).
 * 
 * To be executed by the thread associated with `a_caller' or by a thread
 * synchronized with it.
 * 
 * Thread-safe.
 * Protected by:
 * - `mutex` of the returned session to update its `is_open`.
 */
#ifdef GE_DEBUG_MODE
extern GE_scoop_session* GE_scoop_session_open(GE_scoop_region* a_caller, GE_scoop_region* a_callee, GE_scoop_session* a_previous_locks_last_session, GE_scoop_session* a_sibling, GE_debug_variable* a_variable);
#else
extern GE_scoop_session* GE_scoop_session_open(GE_scoop_region* a_caller, GE_scoop_region* a_callee, GE_scoop_session* a_previous_locks_last_session, GE_scoop_session* a_sibling);
#endif

/* 
 * Exit from SCOOP session `a_session' at the end of a feature with arguments of separate type
 * or at the end of an inline separate instruction. Note that some enclosing feature or inline
 * separate instruction might still be using this session to register subsequent calls.
 * 
 * To be executed by the thread associated with `a_caller' or by a thread
 * synchronized with it.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_session->mutex`.
 * - `a_session->callee->mutex` when it is a passive region.
 */
extern void GE_scoop_session_close(GE_scoop_region* a_caller, GE_scoop_session* a_session, uint8_t a_no_wait_condition_notification);

/*
 * New of SCOOP synchronization.
 */
extern GE_scoop_synchronization* GE_new_scoop_synchronization(void);

/*
 * Free memory allocated by `a_synchronization'.
 */
extern void GE_free_scoop_synchronization(GE_scoop_synchronization* a_synchronization);

/* 
 * New SCOOP call.
 */
extern GE_scoop_call* GE_new_scoop_call(GE_scoop_region* a_caller, uint8_t a_is_synchronous, void (*a_execute)(GE_context*, GE_scoop_session*, GE_scoop_call*), size_t a_size);

/* 
 * Add SCOOP call `a_call' to `a_session'.
 *
 * To be executed by the thread associated with the caller of `a_session'.
 * 
 * Thread-safe.
 */
extern void GE_scoop_session_add_call(GE_scoop_session* a_session, GE_scoop_call* a_call);

/*
 * Add a synchronization call between `a_caller' and the callee of `a_session' if not synchronized yet.
 *
 * To be executed by the thread associated with `a_caller'.
 * 
 * Thread-safe.
 */
#ifdef GE_DEBUG_MODE
extern void GE_scoop_session_add_sync_call(GE_scoop_region* a_caller, GE_scoop_session* a_session, const char* a_class_name, const char* a_feature_name);
#else
extern void GE_scoop_session_add_sync_call(GE_scoop_region* a_caller, GE_scoop_session* a_session);
#endif

/* 
 * Add a SCOOP call to `a_session' to indicate that `a_session` is running.
 * Used for multisession synchronization.
 *
 * To be executed by the thread associated with `a_caller'.
 * 
 * Thread-safe.
 */
extern void GE_scoop_session_add_running_call(GE_scoop_region* a_caller, GE_scoop_session* a_session, GE_scoop_synchronization* a_synchronization);

/* 
 * Add a SCOOP call to `a_session' to indicate that `a_session` is waiting
 * for another session to start running.
 * Used for multisession synchronization.
 *
 * To be executed by the thread associated with `a_caller'.
 * 
 * Thread-safe.
 */
extern void GE_scoop_session_add_waiting_call(GE_scoop_region* a_caller, GE_scoop_session* a_session, GE_scoop_synchronization* a_synchronization);


/*
 * New of SCOOP precondition to indicate that `a_caller' failed to satisfy
 * a wait precondition.
 */
extern GE_scoop_precondition* GE_new_scoop_precondition(GE_scoop_region* a_caller);

/*
 * Indicate that some preconditions in `a_precondition->caller' are waiting for
 * some activity in `a_callee'.
 *
 * To be executed by the thread associated with `a_precondition->a_caller'.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_callee->mutex`.
 */
extern void GE_scoop_region_add_precondition(GE_scoop_precondition* a_precondition, GE_scoop_region* a_callee);

/*
 * Indicate that the preconditions in `a_precondition->caller' are not
 * waiting for some activity in `a_callee' anymore.
 *
 * To be executed by the thread associated with `a_precondition->a_caller'.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_callee->mutex`.
 */
extern void GE_scoop_region_remove_precondition(GE_scoop_precondition* a_precondition, GE_scoop_region* a_callee);

/*
 * Indicate that `a_caller' is starting to wait for any activity to occur on the callees
 * of the preconditions recently added.
 *
 * To be executed by the thread associated with `a_caller'.
 * 
 * Thread-safe.
 */
extern void GE_scoop_region_wait_preconditions(GE_scoop_region* a_caller);

/*
 * Let `a_context' become the new context of `a_region'.
 * Note that `a_context' may be NULL (in case of a passive region).
 */
extern void GE_scoop_region_set_context(GE_scoop_region* a_region, GE_context* a_context);

/*
 * Let the processor of `a_caller' execute the calls of `a_callee' and vice-versa.
 *
 * To be executed by the thread associated with the caller of `a_session', or
 * by a thead synchronized with it.
 * 
 * Thread-safe.
 */
extern void GE_scoop_region_impersonate(GE_scoop_region* a_caller, GE_scoop_region* a_callee);

/*
 * Does the callee's region of `a_session' allow the procesor of its caller's region
 * to execute separate calls on behalf of the processor of the callee's region?
 * Note that impersonation is forced when `a_session' is synchronized
 * (which means that we're calling back the callee in a synchronous call).
 * 
 * To be executed by the thread associated with the caller of `a_session', or
 * by a thead synchronized with it.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_session->callee->mutex`.
 */
extern uint8_t GE_scoop_session_is_impersonation_allowed(GE_scoop_session* a_session);

/*
 * Indicate whether `a_region' allows or not the processors of the regions of callers
 * to execute separate calls on behalf of its processor.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_region->mutex`
 */
extern void GE_scoop_region_set_impersonation_allowed(GE_scoop_region* a_region, uint8_t a_value);

/*
 * Is `a_callee' locked (directly or indirectly) by the processor of `a_caller'?
 *
 * To be executed by the thread associated with `a_caller'.
 *
 * Thread-safe.
 */
extern char GE_scoop_region_has_lock_on(GE_scoop_region* a_caller, GE_scoop_region* a_callee);

/*
 * Did the processor of the callee's region of `a_session' synchronously
 * trigger directly or indirectly the calls of this session? 
 * Needed in case of callbacks.
 * 
 * To be executed by the thread associated with the caller of `a_session', or
 * by a thead synchronized with it.
 * 
 * Thread-safe.
 */
#define GE_scoop_session_is_synchronized(a_session) (a_session)->is_synchronized

/*
 * Has some Eiffel code been called within `a_session'?
 *
 * Thread-safe.
 * Protected by:
 * - `a_session->mutex`.
 */
extern uint8_t GE_scoop_session_was_eiffel_called(GE_scoop_session* a_session);

/*
 * Indicate that some Eiffel code been called or not within `a_session'.
 *
 * Thread-safe.
 * Protected by:
 * - `a_session->mutex`.
 */
extern void GE_scoop_session_set_eiffel_called(GE_scoop_session* a_session, uint8_t a_value);

/*
 * Number of times `a_session` is being open. When 0, no more calls will be added.
 *
 * To be executed by the thread associated with the caller of `a_session'.
 *
 * Thread-safe.
 * Protected by:
 * - `a_session->mutex`.
 */
extern uint32_t GE_scoop_session_is_open(GE_scoop_session* a_session);

/*
 * Is `a_session` already running?
 *
 * To be executed by the thread associated with the caller of `a_session'.
 * 
 * Thread-safe.
 * Protected by:
 * - `a_session->callee->mutex`.
 */
extern uint8_t GE_scoop_session_is_running(GE_scoop_session* a_session);

/*
 * Perform lock passing from the processor of `a_caller' to the processor of `a_callee' 
 * in case of a synchronous call.
 * 
 * To be executed by the thread associated with `a_caller' or by a thread
 * synchronized with it.
 * 
 * Thread-safe.
 */
extern void GE_scoop_region_pass_locks(GE_scoop_region* a_caller, GE_scoop_region* a_callee);

/*
 * Release locks which were passed from the processor of `a_caller' to the processor of `a_callee'
 * in case of a synchronous call.
 * 
 * To be executed by the thread associated with `a_caller' or by a thread
 * synchronized with it.
 * 
 * Thread-safe.
 */
extern void GE_scoop_region_release_locks(GE_scoop_region* a_caller, GE_scoop_region* a_callee);

/*
 * Execute the main loop of the SCOOP processor of `a_context->region'.
 */
extern void GE_scoop_processor_run(GE_context* a_context);

/* 
 * Initialization of SCOOP.
 */
extern void GE_init_scoop(GE_context* a_context);

#ifdef __cplusplus
}
#endif

#endif
#endif
