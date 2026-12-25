#include "typelib.hh"

#include <typelib/typevisitor.hh>
#include <typelib/pluginmanager.hh>
#include <typelib/importer.hh>
#include <typelib/utilmm/configset.hh>
#include <boost/predef/other/endian.h>

using namespace Typelib;
using utilmm::config_set;
using std::string;

using namespace typelib_ruby;
static VALUE mTypelib   = Qnil;

/**********************************************************************
 *
 * Extension of the standard libraries
 *
 */

static VALUE kernel_is_immediate(VALUE klass, VALUE object)
{ return IMMEDIATE_P(object) ? Qtrue : Qfalse; }
/* call-seq:
 *  numeric?    => true or false
 *
 * Returns true if the receiver is either a Fixnum or a Float
 */
static VALUE kernel_is_numeric(VALUE klass, VALUE object)
{
    return (FIXNUM_P(object) || TYPE(object) == T_FLOAT || TYPE(object) == T_BIGNUM) ? Qtrue : Qfalse;
}



static VALUE typelib_is_big_endian(VALUE mod)
{
#if BOOST_ENDIAN_BIG_BYTE
    return Qtrue;
#elif BOOST_ENDIAN_LITTLE_BYTE
    return Qfalse;
#else
#error "this platform is not detected as byte-big or byte-little endian. This is unsupported by Typelib"
#endif
}

/* Since Ruby 3.2 a class copies its allocator from its superclass when it is
 * created. typelib.rb defines subclasses of Type and Registry in Ruby before
 * this extension is loaded, i.e. before the allocators below exist, so those
 * subclasses would allocate plain objects and every call into the extension
 * would fail with "wrong argument type ... (expected Data)". Hand the
 * allocator down to the subclasses that already exist.
 */
static void propagate_allocator(VALUE klass)
{
    ID subclasses = rb_intern("subclasses");
    if (!rb_respond_to(klass, subclasses))
        return; // Ruby < 3.1 looks the allocator up through the ancestors
    rb_alloc_func_t alloc = rb_get_alloc_func(klass);
    if (!alloc)
        return;
    VALUE subs = rb_funcall(klass, subclasses, 0);
    for (long i = 0; i < RARRAY_LEN(subs); ++i)
    {
        VALUE sub = rb_ary_entry(subs, i);
        rb_define_alloc_func(sub, alloc);
        propagate_allocator(sub);
    }
}

extern "C" void Init_typelib_ruby()
{
    mTypelib  = rb_define_module("Typelib");
    Typelib_init_values();
    Typelib_init_strings();
    Typelib_init_registry();
    Typelib_init_memory();
    Typelib_init_metadata();

    propagate_allocator(cType);
    propagate_allocator(cRegistry);
    propagate_allocator(rb_const_get(mTypelib, rb_intern("MetaData")));

    rb_define_singleton_method(mTypelib, "big_endian?", RUBY_METHOD_FUNC(typelib_is_big_endian), 0);

    rb_define_singleton_method(rb_mKernel, "immediate?", RUBY_METHOD_FUNC(kernel_is_immediate), 1);
    rb_define_singleton_method(rb_mKernel, "numeric?", RUBY_METHOD_FUNC(kernel_is_numeric), 1);
}

