Values and descriptions
=======================

What the Core, a test or a client library uses to handle a value or a port whose C++ type it does not know. A node rarely needs it.

Values
------

.. doxygenstruct:: poseidon::Value

.. doxygenstruct:: poseidon::Field

.. doxygentypedef:: poseidon::List

.. doxygentypedef:: poseidon::Record

.. doxygenfunction:: poseidon::to_text

.. doxygenfunction:: poseidon::shape_name

Types
-----

.. doxygenstruct:: poseidon::Type

.. doxygenstruct:: poseidon::FieldSpec

.. doxygentypedef:: poseidon::TypeTable

.. doxygenfunction:: poseidon::type_name

.. doxygenfunction:: poseidon::type_from_name

.. doxygenfunction:: poseidon::malformed

.. doxygenfunction:: poseidon::coerce

.. doxygenfunction:: poseidon::type_hash(const Type&)

.. doxygenfunction:: poseidon::type_hash(const TypeTable&)

.. doxygenfunction:: poseidon::described

.. doxygenfunction:: poseidon::fnv1a

From C++ and back
-----------------

.. doxygenconcept:: poseidon::Plain

.. doxygenfunction:: poseidon::type_of

.. doxygenfunction:: poseidon::from_value

Ports as data
-------------

.. doxygenenum:: poseidon::Kind

.. doxygenstruct:: poseidon::Port

.. doxygentypedef:: poseidon::Binding

.. doxygenstruct:: poseidon::Unbound

.. doxygenfunction:: poseidon::in

.. doxygenfunction:: poseidon::out

.. doxygenfunction:: poseidon::binds

.. doxygenfunction:: poseidon::unmet

.. doxygenfunction:: poseidon::may_be_unbound
