with Ada.Text_IO; use Ada.Text_IO;

--  A greeting.
package body Greet is

   type Color is (Red, Green);

   procedure Hello (Name : String) is
   begin
      for I in 1 .. 3 loop
         Put_Line ("Hello " & Name);
      end loop;
   end Hello;

   function Double (X : Integer) return Integer is
   begin
      return X * 2;
   end Double;

end Greet;
