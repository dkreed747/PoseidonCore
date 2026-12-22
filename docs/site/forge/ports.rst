Ports
=====

A node reads and writes only through its ports, which are members of its class.

.. doxygenclass:: poseidon::In

.. doxygenclass:: poseidon::Out

Large values
------------

A list of a thousand contacts is fine on a port. A read lends it until the tick ends, so ten nodes
that read it cost about as much as one. To keep it for a later tick, copy it into a
:cpp:class:`poseidon::State`.

The compiler does not catch a node that keeps a reference, a pointer or a view instead. A test under
AddressSanitizer in a debug build does, as in the ``asan`` preset, if the port is bound to a key and
not to a literal.

Keep an image, a grid or raw sonar inside your plugin, and publish what you found in it: the
contacts, not the pixels. The Core checks every number at every write, and one in a list takes 40
bytes. Draw the line at about 100,000 numbers in one value.

Bindings and checks
-------------------

.. doxygenstruct:: poseidon::Ref

.. doxygentypedef:: poseidon::Check

What a node remembers
---------------------

.. doxygenclass:: poseidon::State

.. doxygenenum:: poseidon::Lasts
