/*
 * Native execution proof of concept: direct native-to-native calls.
 *
 * A "pure scalar" function (int/float parameters and return value, only scalar
 * locals, arithmetic, comparisons, branches and calls to other such functions)
 * gets a second compiled version, the "clone", with a plain C calling
 * convention: arguments and the result travel in CPU registers, there is no VM
 * call frame and no zval.
 *
 * The clone cannot do anything observable besides returning a value, so every
 * situation it does not handle is a bailout: it sets zend_jit_native_bailout
 * and returns, every clone up the stack does the same, and the regular compiled
 * function that entered the clone simply runs its normal body from the start.
 * Bailouts cover integer overflow, division by zero, a pending VM interrupt
 * (timeouts, signals) and a nearly exhausted C stack.
 *
 * The regular version of the function calls the clone right after it has
 * received and type-checked its arguments (see zend_jit_native_emit_entry()).
 *
 * Limits: non-ZTS 64-bit builds, opcache.jit trigger "on script load" (function
 * JIT), functions of one script only.
 */

#if !defined(ZTS) && SIZEOF_ZEND_LONG == 8
# define ZEND_JIT_NATIVE_CALLS 1
#else
# define ZEND_JIT_NATIVE_CALLS 0
#endif

#if ZEND_JIT_NATIVE_CALLS

#define ZEND_JIT_NATIVE_MAX_ARGS 6

typedef struct _zend_jit_native_func {
	const zend_op_array *op_array;
	zend_ssa             ssa;      /* the function's SSA with types inferred for the clone */
	zend_call_info     **call_map;
	void               **slot;     /* holds the clone's address; lives in the JIT buffer */
	ir_type              ret_type;
	ir_type              arg_types[ZEND_JIT_NATIVE_MAX_ARGS];
	bool                 ok;
} zend_jit_native_func;

typedef struct _zend_jit_native_ctx {
	zend_jit_ctx          j;
	zend_jit_native_func *func;
	const zend_op_array  *op_array;
	zend_ssa             *ssa;
	ir_ref               *val;       /* SSA variable -> IR value */
	ir_ref               *bb_start;  /* block -> MERGE/BEGIN/LOOP_BEGIN */
	ir_ref               *edges;     /* predecessor slot -> END of that edge */
	ir_ref                params[ZEND_JIT_NATIVE_MAX_ARGS];
	/* loop PHI inputs that are defined later */
	struct { ir_ref phi; int pos; int src; } *pending;
	int                   pending_count;
} zend_jit_native_ctx;

static uint8_t zend_jit_native_bailout = 0;
static HashTable zend_jit_native_table;
static bool zend_jit_native_table_used = false;
static zend_op zend_jit_native_return_op;
static bool zend_jit_native_return_op_ready = false;

static zend_jit_native_func *zend_jit_native_find(const zend_op_array *op_array)
{
	if (!zend_jit_native_table_used) {
		return NULL;
	}
	return zend_hash_index_find_ptr(&zend_jit_native_table, (zend_ulong)(uintptr_t)op_array->opcodes);
}

/* int -> IR_LONG, float -> IR_DOUBLE, anything else -> IR_VOID */
static ir_type zend_jit_native_decl_type(zend_type type)
{
	if (!ZEND_TYPE_IS_SET(type) || ZEND_TYPE_IS_COMPLEX(type)) {
		return IR_VOID;
	}
	if (ZEND_TYPE_PURE_MASK(type) == MAY_BE_LONG) {
		return IR_LONG;
	} else if (ZEND_TYPE_PURE_MASK(type) == MAY_BE_DOUBLE) {
		return IR_DOUBLE;
	}
	return IR_VOID;
}

static ir_type zend_jit_native_var_type(const zend_ssa *ssa, int var)
{
	uint32_t info = ssa->var_info[var].type;
	uint32_t type = info & MAY_BE_ANY;

	if (info & (MAY_BE_UNDEF|MAY_BE_REF)) {
		return IR_VOID;
	} else if (type == MAY_BE_LONG) {
		return IR_LONG;
	} else if (type == MAY_BE_DOUBLE) {
		return IR_DOUBLE;
	} else if (type && !(type & ~MAY_BE_BOOL)) {
		return IR_BOOL;
	}
	return IR_VOID;
}

/* Checks that need no code generation. */
static bool zend_jit_native_is_candidate(const zend_op_array *op_array, const zend_func_info *info, zend_jit_native_func *func)
{
	if (!(op_array->fn_flags2 & ZEND_ACC2_NATIVE_EXECUTION)
	 || !op_array->function_name
	 || op_array->scope
	 || (op_array->fn_flags & (ZEND_ACC_CLOSURE|ZEND_ACC_GENERATOR|ZEND_ACC_VARIADIC
			|ZEND_ACC_RETURN_REFERENCE|ZEND_ACC_HAS_FINALLY_BLOCK))
	 || !(op_array->fn_flags & ZEND_ACC_HAS_RETURN_TYPE)
	 || op_array->last_try_catch
	 || op_array->static_variables
	 || op_array->num_args == 0
	 || op_array->num_args > ZEND_JIT_NATIVE_MAX_ARGS
	 || op_array->required_num_args != op_array->num_args
	 || !info->ssa.ops
	 || !info->ssa.vars
	 || !info->ssa.var_info
	 || (info->ssa.cfg.flags & (ZEND_FUNC_INDIRECT_VAR_ACCESS|ZEND_FUNC_IRREDUCIBLE))) {
		return false;
	}

	func->ret_type = zend_jit_native_decl_type(op_array->arg_info[-1].type);
	if (func->ret_type == IR_VOID) {
		return false;
	}
	for (uint32_t i = 0; i < op_array->num_args; i++) {
		if (ZEND_ARG_SEND_MODE(&op_array->arg_info[i]) != ZEND_SEND_BY_VAL) {
			return false;
		}
		func->arg_types[i] = zend_jit_native_decl_type(op_array->arg_info[i].type);
		if (func->arg_types[i] == IR_VOID) {
			return false;
		}
	}
	return true;
}

/* ---- code generation for one clone ---- */

#define jit (&n->j)

static ir_ref zend_jit_native_get(zend_jit_native_ctx *n, int var)
{
	/* Pi nodes only refine the type of their source on one CFG edge. */
	while (!n->val[var]) {
		const zend_ssa_phi *phi = n->ssa->vars[var].definition_phi;

		if (!phi || phi->pi < 0) {
			return IR_UNUSED;
		}
		var = phi->sources[0];
	}
	return n->val[var];
}

static bool zend_jit_native_operand(zend_jit_native_ctx *n, const zend_op *opline, uint8_t op_type, znode_op op, int ssa_var, ir_ref *ref, ir_type *type)
{
	if (op_type == IS_CONST) {
		const zval *zv = RT_CONSTANT(opline, op);

		switch (Z_TYPE_P(zv)) {
			case IS_LONG:
				*type = IR_LONG;
				*ref = ir_CONST_LONG(Z_LVAL_P(zv));
				return true;
			case IS_DOUBLE:
				*type = IR_DOUBLE;
				*ref = ir_CONST_DOUBLE(Z_DVAL_P(zv));
				return true;
			case IS_TRUE:
			case IS_FALSE:
				*type = IR_BOOL;
				*ref = ir_CONST_BOOL(Z_TYPE_P(zv) == IS_TRUE);
				return true;
			default:
				return false;
		}
	} else if ((op_type & (IS_CV|IS_TMP_VAR|IS_VAR)) && ssa_var >= 0) {
		*type = zend_jit_native_var_type(n->ssa, ssa_var);
		if (*type == IR_VOID) {
			return false;
		}
		*ref = zend_jit_native_get(n, ssa_var);
		return *ref != IR_UNUSED;
	}
	return false;
}

/* Binds the value to the SSA variable; the inferred type must be what we computed. */
static bool zend_jit_native_def(zend_jit_native_ctx *n, int ssa_var, ir_ref ref, ir_type type)
{
	if (ssa_var < 0) {
		return true;
	}
	if (zend_jit_native_var_type(n->ssa, ssa_var) != type) {
		return false;
	}
	n->val[ssa_var] = ref;
	return true;
}

static ir_ref zend_jit_native_zero(zend_jit_native_ctx *n, ir_type type)
{
	return type == IR_DOUBLE ? ir_CONST_DOUBLE(0.0) : ir_CONST_LONG(0);
}

static void zend_jit_native_bailout_if(zend_jit_native_ctx *n, ir_ref cond)
{
	ir_ref if_bailout = ir_IF(cond);

	ir_IF_TRUE_cold(if_bailout);
	ir_STORE(ir_CONST_ADDR(&zend_jit_native_bailout), ir_CONST_U8(1));
	ir_RETURN(zend_jit_native_zero(n, n->func->ret_type));
	ir_IF_FALSE(if_bailout);
}

static ir_ref zend_jit_native_to_double(zend_jit_native_ctx *n, ir_ref ref, ir_type type)
{
	return type == IR_DOUBLE ? ref : ir_INT2D(ref);
}

static ir_ref zend_jit_native_to_bool(zend_jit_native_ctx *n, ir_ref ref, ir_type type)
{
	if (type == IR_BOOL) {
		return ref;
	} else if (type == IR_DOUBLE) {
		return ir_CMP_OP(IR_NE, ref, ir_CONST_DOUBLE(0.0));
	}
	return ir_CMP_OP(IR_NE, ref, ir_CONST_LONG(0));
}

/* +, -, *, /, %, bitwise and shifts on already loaded operands. */
static bool zend_jit_native_binary(zend_jit_native_ctx *n, const zend_op *opline, uint8_t opcode, ir_ref op1, ir_type t1, ir_ref op2, ir_type t2, ir_ref *res, ir_type *res_type)
{
	if (t1 == IR_BOOL || t2 == IR_BOOL) {
		return false;
	}
	switch (opcode) {
		case ZEND_ADD:
		case ZEND_SUB:
		case ZEND_MUL:
			if (t1 == IR_LONG && t2 == IR_LONG) {
				/* PHP turns an overflowing int result into a float (or, for a typed int
				 * local, throws): leave both to the regular version. */
				*res = ir_BINARY_OP_L(
					opcode == ZEND_ADD ? IR_ADD_OV : (opcode == ZEND_SUB ? IR_SUB_OV : IR_MUL_OV), op1, op2);
				zend_jit_native_bailout_if(n, ir_OVERFLOW(*res));
				*res_type = IR_LONG;
			} else {
				*res = ir_BINARY_OP_D(
					opcode == ZEND_ADD ? IR_ADD : (opcode == ZEND_SUB ? IR_SUB : IR_MUL),
					zend_jit_native_to_double(n, op1, t1), zend_jit_native_to_double(n, op2, t2));
				*res_type = IR_DOUBLE;
			}
			return true;
		case ZEND_DIV:
			if (t1 == IR_LONG && t2 == IR_LONG) {
				/* int / int is int or float depending on the values */
				return false;
			}
			op2 = zend_jit_native_to_double(n, op2, t2);
			/* DivisionByZeroError */
			zend_jit_native_bailout_if(n, ir_CMP_OP(IR_EQ, op2, ir_CONST_DOUBLE(0.0)));
			*res = ir_BINARY_OP_D(IR_DIV, zend_jit_native_to_double(n, op1, t1), op2);
			*res_type = IR_DOUBLE;
			return true;
		case ZEND_MOD:
			if (t1 != IR_LONG || t2 != IR_LONG || opline->op2_type != IS_CONST
			 || Z_LVAL_P(RT_CONSTANT(opline, opline->op2)) == 0
			 || Z_LVAL_P(RT_CONSTANT(opline, opline->op2)) == -1) {
				return false;
			}
			*res = ir_BINARY_OP_L(IR_MOD, op1, op2);
			*res_type = IR_LONG;
			return true;
		case ZEND_BW_AND:
		case ZEND_BW_OR:
		case ZEND_BW_XOR:
			if (t1 != IR_LONG || t2 != IR_LONG) {
				return false;
			}
			*res = ir_BINARY_OP_L(
				opcode == ZEND_BW_AND ? IR_AND : (opcode == ZEND_BW_OR ? IR_OR : IR_XOR), op1, op2);
			*res_type = IR_LONG;
			return true;
		case ZEND_SL:
		case ZEND_SR:
			if (t1 != IR_LONG || t2 != IR_LONG || opline->op2_type != IS_CONST
			 || Z_LVAL_P(RT_CONSTANT(opline, opline->op2)) < 0
			 || Z_LVAL_P(RT_CONSTANT(opline, opline->op2)) >= SIZEOF_ZEND_LONG * 8) {
				return false;
			}
			*res = ir_BINARY_OP_L(opcode == ZEND_SL ? IR_SHL : IR_SAR, op1, op2);
			*res_type = IR_LONG;
			return true;
	}
	return false;
}

static bool zend_jit_native_call(zend_jit_native_ctx *n, const zend_op *opline, const zend_ssa_op *ssa_op)
{
	/* a function without calls has no call map */
	const zend_call_info *call_info = n->func->call_map ? n->func->call_map[opline - n->op_array->opcodes] : NULL;
	zend_jit_native_func *callee;
	ir_ref args[ZEND_JIT_NATIVE_MAX_ARGS];
	ir_ref ref;

	if (!call_info
	 || call_info->caller_call_opline != opline
	 || !call_info->callee_func
	 || call_info->callee_func->type != ZEND_USER_FUNCTION
	 || call_info->send_unpack
	 || call_info->named_args
	 || call_info->is_prototype
	 || call_info->is_frameless) {
		return false;
	}
	callee = zend_jit_native_find(&call_info->callee_func->op_array);
	if (!callee || !callee->ok || call_info->num_args != callee->op_array->num_args) {
		return false;
	}

	for (uint32_t i = 0; i < call_info->num_args; i++) {
		const zend_op *send = call_info->arg_info[i].opline;
		ir_type type;

		if (!send
		 || (send->opcode != ZEND_SEND_VAL && send->opcode != ZEND_SEND_VAR)
		 || send->op2_type == IS_CONST
		 || !zend_jit_native_operand(n, send, send->op1_type, send->op1,
				n->ssa->ops[send - n->op_array->opcodes].op1_use, &ref, &type)) {
			return false;
		}
		if (type == callee->arg_types[i]) {
			args[i] = ref;
		} else if (type == IR_LONG && callee->arg_types[i] == IR_DOUBLE) {
			/* int to float is the one coercion that every mode allows */
			args[i] = ir_INT2D(ref);
		} else {
			return false;
		}
	}

	ref = ir_CALL_N(callee->ret_type, ir_LOAD_A(ir_CONST_ADDR(callee->slot)), call_info->num_args, args);
	zend_jit_native_bailout_if(n, ir_LOAD_U8(ir_CONST_ADDR(&zend_jit_native_bailout)));

	return zend_jit_native_def(n, ssa_op->result_def, ref, callee->ret_type);
}

static bool zend_jit_native_op(zend_jit_native_ctx *n, const zend_op *opline, const zend_ssa_op *ssa_op)
{
	ir_ref op1 = IR_UNUSED, op2 = IR_UNUSED, ref;
	ir_type t1 = IR_VOID, t2 = IR_VOID, type;

#define NATIVE_OP1() \
	if (!zend_jit_native_operand(n, opline, opline->op1_type, opline->op1, ssa_op->op1_use, &op1, &t1)) return false
#define NATIVE_OP2() \
	if (!zend_jit_native_operand(n, opline, opline->op2_type, opline->op2, ssa_op->op2_use, &op2, &t2)) return false

	switch (opline->opcode) {
		case ZEND_NOP:
		case ZEND_JMP:
			return true;
		case ZEND_FREE:
			return ssa_op->op1_use >= 0 && zend_jit_native_var_type(n->ssa, ssa_op->op1_use) != IR_VOID;
		case ZEND_RECV:
			if (opline->op1.num < 1 || opline->op1.num > n->op_array->num_args) {
				return false;
			}
			return zend_jit_native_def(n, ssa_op->result_def,
				n->params[opline->op1.num - 1], n->func->arg_types[opline->op1.num - 1]);
		case ZEND_QM_ASSIGN:
			NATIVE_OP1();
			return zend_jit_native_def(n, ssa_op->result_def, op1, t1)
				&& zend_jit_native_def(n, ssa_op->op1_def, op1, t1);
		case ZEND_ASSIGN:
			if (opline->op1_type != IS_CV) {
				return false;
			}
			NATIVE_OP2();
			return zend_jit_native_def(n, ssa_op->op1_def, op2, t2)
				&& zend_jit_native_def(n, ssa_op->op2_def, op2, t2)
				&& zend_jit_native_def(n, ssa_op->result_def, op2, t2);
		case ZEND_ADD:
		case ZEND_SUB:
		case ZEND_MUL:
		case ZEND_DIV:
		case ZEND_MOD:
		case ZEND_BW_AND:
		case ZEND_BW_OR:
		case ZEND_BW_XOR:
		case ZEND_SL:
		case ZEND_SR:
			NATIVE_OP1();
			NATIVE_OP2();
			return zend_jit_native_binary(n, opline, opline->opcode, op1, t1, op2, t2, &ref, &type)
				&& zend_jit_native_def(n, ssa_op->result_def, ref, type);
		case ZEND_ASSIGN_OP:
			if (opline->op1_type != IS_CV) {
				return false;
			}
			NATIVE_OP1();
			NATIVE_OP2();
			return zend_jit_native_binary(n, opline, opline->extended_value, op1, t1, op2, t2, &ref, &type)
				&& zend_jit_native_def(n, ssa_op->op1_def, ref, type)
				&& zend_jit_native_def(n, ssa_op->result_def, ref, type);
		case ZEND_PRE_INC:
		case ZEND_PRE_DEC:
		case ZEND_POST_INC:
		case ZEND_POST_DEC: {
			bool inc = opline->opcode == ZEND_PRE_INC || opline->opcode == ZEND_POST_INC;
			bool pre = opline->opcode == ZEND_PRE_INC || opline->opcode == ZEND_PRE_DEC;

			if (opline->op1_type != IS_CV) {
				return false;
			}
			NATIVE_OP1();
			if (t1 == IR_LONG) {
				ref = ir_BINARY_OP_L(inc ? IR_ADD_OV : IR_SUB_OV, op1, ir_CONST_LONG(1));
				zend_jit_native_bailout_if(n, ir_OVERFLOW(ref));
			} else if (t1 == IR_DOUBLE) {
				ref = ir_BINARY_OP_D(inc ? IR_ADD : IR_SUB, op1, ir_CONST_DOUBLE(1.0));
			} else {
				return false;
			}
			return zend_jit_native_def(n, ssa_op->op1_def, ref, t1)
				&& zend_jit_native_def(n, ssa_op->result_def, pre ? ref : op1, t1);
		}
		case ZEND_IS_SMALLER:
		case ZEND_IS_SMALLER_OR_EQUAL:
		case ZEND_IS_EQUAL:
		case ZEND_IS_NOT_EQUAL:
		case ZEND_IS_IDENTICAL:
		case ZEND_IS_NOT_IDENTICAL: {
			ir_op op;

			NATIVE_OP1();
			NATIVE_OP2();
			if (t1 != t2) {
				if (t1 == IR_BOOL || t2 == IR_BOOL
				 || opline->opcode == ZEND_IS_IDENTICAL || opline->opcode == ZEND_IS_NOT_IDENTICAL) {
					return false;
				}
				/* int against float compares as float */
				op1 = zend_jit_native_to_double(n, op1, t1);
				op2 = zend_jit_native_to_double(n, op2, t2);
			} else if (t1 == IR_BOOL
			 && (opline->opcode == ZEND_IS_SMALLER || opline->opcode == ZEND_IS_SMALLER_OR_EQUAL)) {
				return false;
			}
			switch (opline->opcode) {
				case ZEND_IS_SMALLER:          op = IR_LT; break;
				case ZEND_IS_SMALLER_OR_EQUAL: op = IR_LE; break;
				case ZEND_IS_EQUAL:
				case ZEND_IS_IDENTICAL:        op = IR_EQ; break;
				default:                       op = IR_NE; break;
			}
			return zend_jit_native_def(n, ssa_op->result_def, ir_CMP_OP(op, op1, op2), IR_BOOL);
		}
		case ZEND_BOOL:
		case ZEND_BOOL_NOT:
			NATIVE_OP1();
			ref = zend_jit_native_to_bool(n, op1, t1);
			if (opline->opcode == ZEND_BOOL_NOT) {
				ref = ir_CMP_OP(IR_EQ, ref, ir_CONST_BOOL(0));
			}
			return zend_jit_native_def(n, ssa_op->result_def, ref, IR_BOOL);
		case ZEND_JMPZ:
		case ZEND_JMPNZ:
			/* the branch itself is emitted at the end of the block */
			NATIVE_OP1();
			return true;
		case ZEND_JMPZ_EX:
		case ZEND_JMPNZ_EX:
			NATIVE_OP1();
			return zend_jit_native_def(n, ssa_op->result_def, zend_jit_native_to_bool(n, op1, t1), IR_BOOL);
		case ZEND_VERIFY_LOCAL_TYPE:
			NATIVE_OP1();
			if (opline->extended_value == MAY_BE_DOUBLE && t1 == IR_LONG) {
				return zend_jit_native_def(n, ssa_op->op1_def, ir_INT2D(op1), IR_DOUBLE);
			}
			if ((opline->extended_value == MAY_BE_LONG && t1 == IR_LONG)
			 || (opline->extended_value == MAY_BE_DOUBLE && t1 == IR_DOUBLE)
			 || (opline->extended_value == MAY_BE_BOOL && t1 == IR_BOOL)) {
				return zend_jit_native_def(n, ssa_op->op1_def, op1, t1);
			}
			return false;
		case ZEND_VERIFY_RETURN_TYPE:
			NATIVE_OP1();
			if (opline->op1_type == IS_CONST) {
				return t1 == n->func->ret_type;
			}
			if (t1 == IR_LONG && n->func->ret_type == IR_DOUBLE) {
				return zend_jit_native_def(n, ssa_op->op1_def, ir_INT2D(op1), IR_DOUBLE);
			}
			return t1 == n->func->ret_type && zend_jit_native_def(n, ssa_op->op1_def, op1, t1);
		case ZEND_RETURN:
			NATIVE_OP1();
			if (t1 != n->func->ret_type) {
				return false;
			}
			ir_RETURN(op1);
			return true;
		case ZEND_INIT_FCALL:
		case ZEND_INIT_FCALL_BY_NAME:
		case ZEND_INIT_NS_FCALL_BY_NAME:
			/* everything is checked and emitted at the call opcode */
			return n->func->call_map && n->func->call_map[opline - n->op_array->opcodes] != NULL;
		case ZEND_SEND_VAL:
		case ZEND_SEND_VAR:
			NATIVE_OP1();
			return zend_jit_native_def(n, ssa_op->op1_def, op1, t1);
		case ZEND_DO_UCALL:
		case ZEND_DO_FCALL:
		case ZEND_DO_FCALL_BY_NAME:
			return zend_jit_native_call(n, opline, ssa_op);
		default:
			return false;
	}

#undef NATIVE_OP1
#undef NATIVE_OP2
}

/* Records the END of the CFG edge from -> to. */
static bool zend_jit_native_edge(zend_jit_native_ctx *n, int from, int to, ir_ref end)
{
	const zend_basic_block *bb = &n->ssa->cfg.blocks[to];
	const int *preds = &n->ssa->cfg.predecessors[bb->predecessor_offset];

	for (uint32_t i = 0; i < bb->predecessors_count; i++) {
		if (preds[i] == from && !n->edges[bb->predecessor_offset + i]) {
			n->edges[bb->predecessor_offset + i] = end;
			if (n->bb_start[to]) {
				/* back edge of a loop that is already open */
				if (n->j.ctx.ir_base[n->bb_start[to]].op != IR_LOOP_BEGIN) {
					return false;
				}
				n->j.ctx.ir_base[end].op = IR_LOOP_END;
				ir_MERGE_SET_OP(n->bb_start[to], i + 1, end);
			}
			return true;
		}
	}
	return false;
}

static bool zend_jit_native_block_start(zend_jit_native_ctx *n, int b)
{
	const zend_basic_block *bb = &n->ssa->cfg.blocks[b];
	const int *preds = &n->ssa->cfg.predecessors[bb->predecessor_offset];
	uint32_t count = bb->predecessors_count;
	bool is_loop = false;

	if (count == 0) {
		if (b != 0) {
			return false;
		}
		n->bb_start[b] = 1; /* START */
	} else {
		ir_ref *inputs = alloca(sizeof(ir_ref) * count);

		for (uint32_t i = 0; i < count; i++) {
			inputs[i] = n->edges[bb->predecessor_offset + i];
			if (!inputs[i]) {
				if (n->bb_start[preds[i]]) {
					/* the predecessor was generated but never reached this block */
					return false;
				}
				is_loop = true;
			}
		}
		if (count == 1) {
			if (is_loop) {
				return false;
			}
			ir_BEGIN(inputs[0]);
		} else {
			ir_MERGE_N(count, inputs);
			if (is_loop) {
				n->j.ctx.ir_base[n->j.ctx.control].op = IR_LOOP_BEGIN;
			}
		}
		n->bb_start[b] = n->j.ctx.control;

		for (const zend_ssa_phi *phi = n->ssa->blocks[b].phis; phi; phi = phi->next) {
			ir_type type;

			if (phi->pi >= 0) {
				continue; /* resolved by zend_jit_native_get() */
			}
			type = zend_jit_native_var_type(n->ssa, phi->ssa_var);
			if (type == IR_VOID) {
				/* e.g. a variable that is not set yet on one path; fine while unused */
				continue;
			}
			for (uint32_t i = 0; i < count; i++) {
				if (zend_jit_native_var_type(n->ssa, phi->sources[i]) != type) {
					return false;
				}
				if (n->edges[bb->predecessor_offset + i]) {
					inputs[i] = zend_jit_native_get(n, phi->sources[i]);
					if (!inputs[i]) {
						return false;
					}
				} else {
					inputs[i] = IR_UNUSED;
				}
			}
			n->val[phi->ssa_var] = ir_PHI_N(type, count, inputs);
			for (uint32_t i = 0; i < count; i++) {
				if (!inputs[i]) {
					n->pending[n->pending_count].phi = n->val[phi->ssa_var];
					n->pending[n->pending_count].pos = i + 1;
					n->pending[n->pending_count].src = phi->sources[i];
					n->pending_count++;
				}
			}
		}
	}

	if (is_loop) {
		/* timeouts and signals must still be noticed in a native loop */
		zend_jit_native_bailout_if(n, ir_LOAD_U8(jit_EG(vm_interrupt)));
	}
	return true;
}

static bool zend_jit_native_block_end(zend_jit_native_ctx *n, int b)
{
	const zend_basic_block *bb = &n->ssa->cfg.blocks[b];
	const zend_op *opline = bb->len ? &n->op_array->opcodes[bb->start + bb->len - 1] : NULL;

	if (!n->j.ctx.control) {
		/* the block ended with RETURN */
		return bb->successors_count == 0;
	}

	if (opline && (opline->opcode == ZEND_JMPZ || opline->opcode == ZEND_JMPNZ
	            || opline->opcode == ZEND_JMPZ_EX || opline->opcode == ZEND_JMPNZ_EX)) {
		const zend_ssa_op *ssa_op = &n->ssa->ops[opline - n->op_array->opcodes];
		bool jump_if_true = opline->opcode == ZEND_JMPNZ || opline->opcode == ZEND_JMPNZ_EX;
		ir_ref cond, if_ref;
		ir_type type;

		if (bb->successors_count != 2 || bb->successors[0] == bb->successors[1]
		 || !zend_jit_native_operand(n, opline, opline->op1_type, opline->op1, ssa_op->op1_use, &cond, &type)) {
			return false;
		}
		if_ref = ir_IF(zend_jit_native_to_bool(n, cond, type));
		/* successors[0] is the jump target, successors[1] the next opcode */
		if (jump_if_true) {
			ir_IF_TRUE(if_ref);
		} else {
			ir_IF_FALSE(if_ref);
		}
		if (!zend_jit_native_edge(n, b, bb->successors[0], ir_END())) {
			return false;
		}
		if (jump_if_true) {
			ir_IF_FALSE(if_ref);
		} else {
			ir_IF_TRUE(if_ref);
		}
		return zend_jit_native_edge(n, b, bb->successors[1], ir_END());
	}

	if (bb->successors_count != 1) {
		return false;
	}
	return zend_jit_native_edge(n, b, bb->successors[0], ir_END());
}

static bool zend_jit_native_generate(zend_jit_native_ctx *n)
{
	const zend_op_array *op_array = n->op_array;
	zend_ssa *ssa = n->ssa;
	int *order = alloca(sizeof(int) * ssa->cfg.blocks_count);
	int count = zend_jit_compute_post_order(&ssa->cfg, 0, order);

	for (uint32_t i = 0; i < op_array->num_args; i++) {
		n->params[i] = ir_PARAM(n->func->arg_types[i], ZSTR_VAL(op_array->vars[i]), i + 1);
	}

	/* Function entry: pending timeout/signal, and C stack exhaustion (the VM
	 * version recurses on the heap-allocated VM stack instead). */
	zend_jit_native_bailout_if(n, ir_LOAD_U8(jit_EG(vm_interrupt)));
#ifdef ZEND_CHECK_STACK_LIMIT
	zend_jit_native_bailout_if(n,
		ir_CMP_OP(IR_ULT, ir_HARD_COPY_A(ir_RLOAD_A(IR_REG_SP)), ir_LOAD_A(jit_EG(stack_limit))));
#endif

	while (count > 0) {
		int b = order[--count];
		const zend_basic_block *bb = &ssa->cfg.blocks[b];

		if (!(bb->flags & ZEND_BB_REACHABLE)) {
			continue;
		}
		if (!zend_jit_native_block_start(n, b)) {
			return false;
		}
		for (uint32_t i = bb->start; i < bb->start + bb->len; i++) {
			if (!n->j.ctx.control) {
				/* code after RETURN in the same block */
				return false;
			}
			if (!zend_jit_native_op(n, &op_array->opcodes[i], &ssa->ops[i])) {
				return false;
			}
		}
		if (!zend_jit_native_block_end(n, b)) {
			return false;
		}
	}

	for (int i = 0; i < n->pending_count; i++) {
		ir_ref ref = zend_jit_native_get(n, n->pending[i].src);

		if (!ref) {
			return false;
		}
		ir_PHI_SET_OP(n->pending[i].phi, n->pending[i].pos, ref);
	}
	return true;
}

#undef jit

/* Builds the clone. With compile == false this only answers "can it be built?". */
static bool zend_jit_native_build(zend_jit_native_func *func, bool compile)
{
	zend_jit_native_ctx n;
	zend_ssa *ssa = &func->ssa;
	void *checkpoint = zend_arena_checkpoint(CG(arena));
	uint32_t phis = 0;
	bool ok;

	for (int b = 0; b < ssa->cfg.blocks_count; b++) {
		for (const zend_ssa_phi *phi = ssa->blocks[b].phis; phi; phi = phi->next) {
			phis += ssa->cfg.blocks[b].predecessors_count;
		}
	}

	memset(&n, 0, sizeof(n));
	n.func = func;
	n.op_array = func->op_array;
	n.ssa = ssa;
	n.val = zend_arena_calloc(&CG(arena), ssa->vars_count, sizeof(ir_ref));
	n.bb_start = zend_arena_calloc(&CG(arena), ssa->cfg.blocks_count, sizeof(ir_ref));
	n.edges = zend_arena_calloc(&CG(arena), ssa->cfg.edges_count + 1, sizeof(ir_ref));
	n.pending = zend_arena_calloc(&CG(arena), phis + 1, sizeof(*n.pending));

	zend_jit_init_ctx(&n.j, IR_FUNCTION);

	ok = zend_jit_native_generate(&n);
	if (ok && compile) {
		size_t size;
		char name[256];
		void *entry;

		snprintf(name, sizeof(name), "NATIVE$%s", ZSTR_VAL(func->op_array->function_name));
		entry = zend_jit_ir_compile(&n.j.ctx, &size, name);
		if (entry) {
			*func->slot = entry;
		} else {
			ok = false;
		}
	}

	zend_jit_free_ctx(&n.j);
	zend_arena_release(&CG(arena), checkpoint);
	return ok;
}

/* Finds the pure scalar functions of a script and compiles their clones. */
static void zend_jit_native_compile_script(const zend_call_graph *call_graph, zend_script *script)
{
	zend_jit_native_func *func;
	bool changed;

	if (!zend_jit_native_table_used) {
		zend_hash_init(&zend_jit_native_table, 8, NULL, NULL, 1);
		zend_jit_native_table_used = true;
	}

	for (uint32_t i = 0; i < call_graph->op_arrays_count; i++) {
		const zend_op_array *op_array = call_graph->op_arrays[i];
		const zend_func_info *info = ZEND_FUNC_INFO(op_array);
		zend_jit_native_func tmp;
		void **slot;

		memset(&tmp, 0, sizeof(tmp));
		if (!info || !zend_jit_native_is_candidate(op_array, info, &tmp)) {
			continue;
		}

		/* The clone bails out on int overflow, so for it int arithmetic always
		 * yields int: infer the types again under that assumption. */
		tmp.op_array = op_array;
		tmp.call_map = info->call_map;
		tmp.ssa = info->ssa;
		tmp.ssa.var_info = NULL;
		if (zend_ssa_inference(&CG(arena), op_array, script, &tmp.ssa,
				(ZCG(accel_directives).optimization_level
					& ~(ZEND_OPTIMIZER_NARROW_TO_DOUBLE|ZEND_OPTIMIZER_NATIVE_INT_OVERFLOW))
				| ZEND_OPTIMIZER_NATIVE_NO_INT_OVERFLOW) != SUCCESS) {
			continue;
		}

		slot = (void**)ZEND_MM_ALIGNED_SIZE_EX((uintptr_t)*dasm_ptr, 16);
		if ((void*)(slot + 2) >= dasm_end) {
			break;
		}
		*slot = NULL;
		*dasm_ptr = (void*)(slot + 2);
		tmp.slot = slot;
		tmp.ok = true;

		func = zend_arena_alloc(&CG(arena), sizeof(zend_jit_native_func));
		*func = tmp;
		zend_hash_index_update_ptr(&zend_jit_native_table, (zend_ulong)(uintptr_t)op_array->opcodes, func);
	}

	/* A function is only eligible if everything it calls is: iterate to a fixed point. */
	do {
		changed = false;
		ZEND_HASH_FOREACH_PTR(&zend_jit_native_table, func) {
			if (func->ok && !zend_jit_native_build(func, false)) {
				func->ok = false;
				changed = true;
			}
		} ZEND_HASH_FOREACH_END();
	} while (changed);

	ZEND_HASH_FOREACH_PTR(&zend_jit_native_table, func) {
		if (func->ok && !zend_jit_native_build(func, true)) {
			/* Other clones may already call this one: give them all up. */
			ZEND_HASH_FOREACH_PTR(&zend_jit_native_table, func) {
				func->ok = false;
			} ZEND_HASH_FOREACH_END();
			break;
		}
	} ZEND_HASH_FOREACH_END();
}

/* The entries point into the compilation arena: forget them when it is released. */
static void zend_jit_native_reset(void)
{
	if (zend_jit_native_table_used) {
		zend_hash_clean(&zend_jit_native_table);
	}
}

/* Address of the clone of op_array, or NULL. */
static void *zend_jit_native_entry(const zend_op_array *op_array)
{
	zend_jit_native_func *func = zend_jit_native_find(op_array);

	return (func && func->ok) ? *func->slot : NULL;
}

/* Emitted in the regular version of the function right after its RECV opcodes:
 *
 *     result = clone(args...);
 *     if (!bailout) return result;   // through the VM's own RETURN handler
 *     bailout = 0;                   // and run the normal body
 */
static void zend_jit_native_emit_entry(zend_jit_ctx *jit, const zend_op_array *op_array)
{
	zend_jit_native_func *func = zend_jit_native_find(op_array);
	zend_jit_addr cv0 = ZEND_ADDR_MEM_ZVAL(ZREG_FP, EX_NUM_TO_VAR(0));
	ir_ref args[ZEND_JIT_NATIVE_MAX_ARGS];
	ir_ref ref, if_bailout;

	if (!zend_jit_native_return_op_ready) {
		/* "RETURN CV0": lets the VM copy the result and tear the frame down. */
		memset(&zend_jit_native_return_op, 0, sizeof(zend_op));
		zend_jit_native_return_op.opcode = ZEND_RETURN;
		zend_jit_native_return_op.op1_type = IS_CV;
		zend_jit_native_return_op.op1.var = EX_NUM_TO_VAR(0);
		zend_jit_native_return_op.op2_type = IS_UNUSED;
		zend_jit_native_return_op.result_type = IS_UNUSED;
		zend_vm_set_opcode_handler(&zend_jit_native_return_op);
		zend_jit_native_return_op_ready = true;
	}

	for (uint32_t i = 0; i < op_array->num_args; i++) {
		zend_jit_addr addr = ZEND_ADDR_MEM_ZVAL(ZREG_FP, EX_NUM_TO_VAR(i));

		args[i] = func->arg_types[i] == IR_DOUBLE ? jit_Z_DVAL(jit, addr) : jit_Z_LVAL(jit, addr);
	}
	ref = ir_CALL_N(func->ret_type, ir_CONST_FUNC(*func->slot), op_array->num_args, args);

	if_bailout = ir_IF(ir_LOAD_U8(ir_CONST_ADDR(&zend_jit_native_bailout)));
	ir_IF_FALSE(if_bailout);
	if (func->ret_type == IR_DOUBLE) {
		jit_set_Z_DVAL(jit, cv0, ref);
		jit_set_Z_TYPE_INFO(jit, cv0, IS_DOUBLE);
	} else {
		jit_set_Z_LVAL(jit, cv0, ref);
		jit_set_Z_TYPE_INFO(jit, cv0, IS_LONG);
	}
	/* Same hand-off as zend_jit_tail_handler(), without touching the tracked IP state:
	 * the other branch continues as if nothing happened. */
	jit_STORE_IP(jit, ir_CONST_ADDR(&zend_jit_native_return_op));
	if (ZEND_VM_KIND == ZEND_VM_KIND_HYBRID) {
		ir_TAILCALL(IR_VOID, ir_CONST_FUNC(zend_jit_native_return_op.handler));
	} else if (GCC_GLOBAL_REGS || ZEND_VM_KIND == ZEND_VM_KIND_TAILCALL) {
		zend_jit_tailcall_handler(jit, ir_CONST_OPCODE_HANDLER_FUNC(zend_jit_native_return_op.handler));
	} else {
		ir_TAILCALL_2(IR_ADDR, ir_CONST_OPCODE_HANDLER_FUNC(zend_jit_native_return_op.handler),
			jit_FP(jit), jit_IP(jit));
	}

	ir_IF_TRUE_cold(if_bailout);
	ir_STORE(ir_CONST_ADDR(&zend_jit_native_bailout), ir_CONST_U8(0));
}

#endif /* ZEND_JIT_NATIVE_CALLS */
