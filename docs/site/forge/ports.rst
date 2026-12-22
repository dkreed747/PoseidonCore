Ports
=====

A node reads and writes only through its ports, which are members of its class.

.. doxygenclass:: poseidon::In

.. doxygenclass:: poseidon::Out

How fresh a value is
--------------------

A plain read gives the value or nothing. ``sample`` also says how old it is and in which tick it was
written. This node acts on each fix once, and tells a sensor that went quiet from one that never
spoke:

.. literalinclude:: ../../../libs/core_engine/tests/freshness_test.cpp
   :language: cpp
   :start-after: // docs: sample
   :end-before: // docs: end sample

.. doxygenstruct:: poseidon::Sample

================================  =========  ==============  ==============  =========
The port is                       ``value``  ``age``         ``tick``        ``bound``
================================  =========  ==============  ==============  =========
Bound to a key with a value       The value  Since written   When written    Yes
Bound to a key that is too old    Null       Since written   When written    Yes
Bound to a key never written      Null       Infinity        0               Yes
Bound to a key at its failsafe    The value  Infinity        0               Yes
A literal, bound or the default   The value  0               1               Yes
Left unbound                      Null       Infinity        0               No
================================  =========  ==============  ==============  =========

A mission's own key can be written twice in one tick. A node that reads it between the two writes
sees the same tick number again in the next tick, so it takes the second value for one it has seen.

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
