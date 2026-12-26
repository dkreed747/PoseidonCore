What stays the same
===================

These five promises begin with version 1.0.0, which is not out yet, and hold until 2.0.0. Before 1.0.0 any
version may break any of them, and ``CHANGELOG.md`` then says what to do about it.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - What you have
     - What a newer version does with it
   * - A program that uses the API
     - It still works. A newer API only adds to the operations, fields and enum values of an older one
   * - A mission, in a file or saved on a Core
     - It loads
   * - The code of a plugin
     - It builds without a change, against Forge and the headers for marine and underwater vehicles. Build it
       again for each version: a Core refuses a plugin that was built for another Forge ABI
   * - The ``state`` folder of a Core
     - It is read: the saved missions, and the record of the mission that was flying. Whether that one goes on
       :doc:`depends on the time and your settings <guide/operate>`, as after any restart
   * - A team of robots
     - Give all of them the same version. A Core that hears a frame of another version drops it, and says so in
       its log. Two versions of Poseidon can have the same frame, and then the log says nothing. ``poseidon
       cores`` lists the version of each Core that it reaches

When you change your own plugin
-------------------------------

A mission that uses your node or type stops loading when a port or a field

- is renamed or taken away,
- gets another type,
- is new and has no default, or loses the default it had.

Then give the changed node or type a new name, and keep the old one for as long as you fly those missions.

With a new field that has a default the mission still loads. But all plugins that share the type need
the same one, or the Core refuses the second. So do all robots of the team, or they do not read each
other's values of that type.

What is not promised
--------------------

- **The way back.** An older version may not read what a newer one saved. Copy the ``state`` folder before
  you update.
- **The platform file.** A newer version may ask you to change it.
- **Defaults.** If the default of a node's port changes, a mission that leaves the port out still loads,
  and flies differently. Write down each value that matters to you.
- **The text of messages.** A program should read the fields of an answer, and not its text.

How it is checked
-----------------

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Promise
     - Check
   * - The API only grows
     - ``libs/triton/tests/record_test.cpp`` compares it with a record of an older one, in each pull request
       that changes code. ``deploy/upgrade.sh`` runs an older client on a newer Core
   * - A mission loads, and the ``state`` folder is read
     - ``deploy/upgrade.sh``: an older Core saves missions and is killed in flight, and the newer one takes
       over. It is run by hand `until there is a release to start from
       <https://github.com/dkreed747/poseidoncore/issues/636>`__
   * - A plugin builds without a change
     - None yet. `It needs a release to start from too
       <https://github.com/dkreed747/poseidoncore/issues/620>`__
   * - A team of one version
     - ``libs/core_team/tests/team_test.cpp`` hears a frame of another version
