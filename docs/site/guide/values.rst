How long a value is good
========================

A read gives the latest value, however old, until its key's max age has passed. When that is too long
for you, ask for the age. In ``src/winch.cpp``, above the last line:

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: fresh
   :end-before: // docs: end fresh

In ``tests/winch_test.cpp``, above the last line. ``tick(0.4)`` ticks 0.4 seconds after the last one:

.. literalinclude:: ../../../plugins/example/tests/winch_test.cpp
   :language: cpp
   :start-after: // docs: fresh
   :end-before: // docs: end fresh

``sample`` never fails for want of a value. It also says whether a value is new since you last looked:
see :doc:`../forge/ports`.

Until the tick ends
-------------------

A read lends the value, it does not copy it. The loan ends with the tick.

=======================================  ==========================================================
You want the value                       Write
=======================================  ==========================================================
In this tick                             ``const Band& band = band_(ctx);``
In a later tick                          A copy: ``Band last_;`` and ``last_ = band_(ctx);``
When the mission resumes                 A copy in a ``State``: see :doc:`progress`
=======================================  ==========================================================

Never keep a reference, a pointer, a ``std::span`` or a ``std::string_view`` to it. The compiler does
not catch that. A test under AddressSanitizer in a debug build does, if the port is bound to a key and
not to a literal.

What to keep off the blackboard
-------------------------------

The keys that nodes and Ios share are the blackboard.

==============================================  =================================================
Keep off it                                     Instead
==============================================  =================================================
An image, a grid, raw sonar                     Keep it in your plugin, and publish what you found
                                                in it: the contacts, not the pixels
A history                                       Each node that needs one keeps its own copies
Two numbers that belong together, in two keys   One struct in one key. Two keys can be a tick apart
How far a node has got                          A ``State``: see :doc:`progress`
==============================================  =================================================

A list of a thousand contacts is fine: ten nodes that read it cost about as much as one. Draw the line
at about 100,000 numbers in one value. The Core checks every number at every write, and one in a list
takes 40 bytes.
